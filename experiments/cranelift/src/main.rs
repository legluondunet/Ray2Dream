// SPDX-License-Identifier: GPL-2.0-only
// Experimental straight-line SH-4 integer blocks. No game code or runtime integration.
use cranelift_codegen::ir::{types, AbiParam, InstBuilder, MemFlags, Value, condcodes::IntCC};
use cranelift_frontend::{FunctionBuilder, FunctionBuilderContext};
use cranelift_jit::{JITBuilder, JITModule};
use cranelift_module::{default_libcall_names, FuncId, Linkage, Module};
use std::collections::BTreeMap;
use std::time::Instant;

type State = [u32; 17]; // R0..R15, cached T. Explicit ABI, not a Ctx cast.
const RAM_BASE:u32=0x8c020000;
const RAM_SIZE:usize=64;
type Ram=[u8;RAM_SIZE];
#[repr(C)]
struct Machine { regs:State, ram:Ram, fault:u32 }
type Native=unsafe extern "C" fn(*mut Machine);
fn ram_offset(addr:u32,width:u32)->Option<usize>{
    if !matches!(width,1|2|4){return None;}
    let offset=addr.checked_sub(RAM_BASE)? as usize;
    if offset.checked_add(width as usize)?>RAM_SIZE{None}else{Some(offset)}
}
// Guest addresses never become host pointers.
unsafe extern "C" fn ram_read(p:*mut Machine,addr:u32,width:u32)->u32{
    let m=unsafe{&mut *p};
    let Some(o)=ram_offset(addr,width) else{m.fault=1;return 0;};
    let mut bytes=[0u8;4];
    bytes[..width as usize].copy_from_slice(&m.ram[o..o+width as usize]);
    u32::from_le_bytes(bytes)
}
unsafe extern "C" fn ram_write(p:*mut Machine,addr:u32,width:u32,val:u32){
    let m=unsafe{&mut *p};
    let Some(o)=ram_offset(addr,width) else{m.fault=1;return;};
    m.ram[o..o+width as usize].copy_from_slice(&val.to_le_bytes()[..width as usize]);
}
fn check_fault(b:&mut FunctionBuilder,p:Value,exit:cranelift_codegen::ir::Block){
    let f=b.ins().load(types::I32,MemFlags::new(),p,std::mem::offset_of!(Machine,fault) as i32);
    let next=b.create_block();
    b.ins().brif(f,exit,&[],next,&[]);
    b.switch_to_block(next);b.seal_block(next);
}

#[derive(Clone,Copy,Debug)]
enum Op { MovI, AddI, Mov, Add, Sub, And, Or, Xor, Not, Neg, Eq, Hs, Ge, Hi, Gt, Tst, Dt, MovT, ClrT, SetT, Nop, Shll, Shlr, Shar, Load(u32,bool), Store(u32,bool) }
fn decode(w: u16) -> Result<Op,String> {
    use Op::*;
    let op = match w {
        0x0009 => Nop, 0x0008 => ClrT, 0x0018 => SetT,
        _ => match w & 0xf000 {
            0xe000 => MovI, 0x7000 => AddI,
            _ => match w & 0xf00f {
                0x6003 => Mov, 0x300c => Add, 0x3008 => Sub,
                0x2009 => And, 0x200b => Or, 0x200a => Xor,
                0x6007 => Not, 0x600b => Neg, 0x3000 => Eq,
                0x3002 => Hs, 0x3003 => Ge, 0x3006 => Hi, 0x3007 => Gt,
                0x2008 => Tst,
                0x6000 => Load(1,false), 0x6001 => Load(2,false), 0x6002 => Load(4,false),
                0x6004 => Load(1,true), 0x6005 => Load(2,true), 0x6006 => Load(4,true),
                0x2000 => Store(1,false), 0x2001 => Store(2,false), 0x2002 => Store(4,false),
                0x2004 => Store(1,true), 0x2005 => Store(2,true), 0x2006 => Store(4,true),
                _ => match w & 0xf0ff {
                    0x4010 => Dt, 0x0029 => MovT,
                    0x4000 => Shll, 0x4001 => Shlr, 0x4021 => Shar,
                    _ => return Err(format!("unsupported SH-4 word {w:04x}")),
                }
            }
        }
    };
    Ok(op)
}
fn get(b: &mut FunctionBuilder, p: Value, r: usize) -> Value {
    b.ins().load(types::I32, MemFlags::new(), p, (r*4) as i32)
}
fn put(b: &mut FunctionBuilder, p: Value, r: usize, v: Value) {
    b.ins().store(MemFlags::new(), v, p, (r*4) as i32);
}
fn compile(module: &mut JITModule, words: &[u16], index: usize, read_id:FuncId, write_id:FuncId) -> Result<FuncId, Box<dyn std::error::Error>> {
    use Op::*;
    if words.is_empty() || words.len() > 64 { return Err("invalid block length".into()); }
    let decoded: Vec<_> = words.iter().map(|&w| decode(w)).collect::<Result<_,_>>()?;
    let mut ctx = module.make_context();
    let ptr = module.target_config().pointer_type();
    ctx.func.signature.params.push(AbiParam::new(ptr));
    let id = module.declare_function(&format!("sh4_block_{index}"), Linkage::Local, &ctx.func.signature)?;
    let rd=module.declare_func_in_func(read_id,&mut ctx.func);
    let wr=module.declare_func_in_func(write_id,&mut ctx.func);
    let mut fbc = FunctionBuilderContext::new();
    let mut b = FunctionBuilder::new(&mut ctx.func, &mut fbc);
    let entry = b.create_block();
    let fault_exit=b.create_block();
    b.append_block_params_for_function_params(entry);
    b.switch_to_block(entry);
    b.seal_block(entry);
    let p = b.block_params(entry)[0];
    for (&word, op) in words.iter().zip(decoded) {
        let n = ((word >> 8)&15) as usize;
        let m = ((word >> 4)&15) as usize;
        let imm = word as u8 as i8 as i64;
        let a = get(&mut b,p,n);
        let x = get(&mut b,p,m);
        let v = match op {
            MovI => b.ins().iconst(types::I32, imm),
            AddI => b.ins().iadd_imm(a,imm),
            Mov => x, Add => b.ins().iadd(a,x), Sub => b.ins().isub(a,x),
            And => b.ins().band(a,x), Or => b.ins().bor(a,x), Xor => b.ins().bxor(a,x),
            Not => b.ins().bnot(x), Neg => b.ins().ineg(x),
            MovT => get(&mut b,p,16),
            Load(width,inc)=>{
                let w=b.ins().iconst(types::I32,width as i64);
                let call=b.ins().call(rd,&[p,x,w]);
                let raw=b.inst_results(call)[0];
                check_fault(&mut b,p,fault_exit);
                if inc && n!=m{
                    let updated=b.ins().iadd_imm(x,width as i64);
                    put(&mut b,p,m,updated);
                }
                match width{
                    1=>{let v=b.ins().ireduce(types::I8,raw);b.ins().sextend(types::I32,v)}
                    2=>{let v=b.ins().ireduce(types::I16,raw);b.ins().sextend(types::I32,v)}
                    _=>raw
                }
            }
            Store(width,dec)=>{
                let addr=if dec{
                    let updated=b.ins().iadd_imm(a,-(width as i64));
                    put(&mut b,p,n,updated);updated
                }else{a};
                // When Rn==Rm, predecrement stores the updated register.
                let value=if dec && n==m{addr}else{x};
                let w=b.ins().iconst(types::I32,width as i64);
                b.ins().call(wr,&[p,addr,w,value]);
                check_fault(&mut b,p,fault_exit);
                continue;
            }
            Nop => continue,
            ClrT | SetT => {
                let t = b.ins().iconst(types::I32, matches!(op,SetT) as i64);
                put(&mut b,p,16,t); continue;
            }
            Eq | Hs | Ge | Hi | Gt | Tst => {
                let flag = match op {
                    Eq => b.ins().icmp(IntCC::Equal,a,x),
                    Hs => b.ins().icmp(IntCC::UnsignedGreaterThanOrEqual,a,x),
                    Ge => b.ins().icmp(IntCC::SignedGreaterThanOrEqual,a,x),
                    Hi => b.ins().icmp(IntCC::UnsignedGreaterThan,a,x),
                    Gt => b.ins().icmp(IntCC::SignedGreaterThan,a,x),
                    Tst => { let z=b.ins().band(a,x); b.ins().icmp_imm(IntCC::Equal,z,0) }
                    _ => unreachable!(),
                };
                let t = b.ins().uextend(types::I32,flag);
                put(&mut b,p,16,t); continue;
            }
            Dt => {
                let d=b.ins().iadd_imm(a,-1);
                let flag=b.ins().icmp_imm(IntCC::Equal,d,0);
                let t=b.ins().uextend(types::I32,flag);
                put(&mut b,p,16,t); d
            }
            Shll | Shlr | Shar => {
                let t=if matches!(op,Shll) { b.ins().ushr_imm(a,31) } else { b.ins().band_imm(a,1) };
                put(&mut b,p,16,t);
                match op { Shll=>b.ins().ishl_imm(a,1), Shlr=>b.ins().ushr_imm(a,1), _=>b.ins().sshr_imm(a,1) }
            }
        };
        put(&mut b,p,n,v);
    }
    b.ins().return_(&[]);
    b.switch_to_block(fault_exit);b.seal_block(fault_exit);b.ins().return_(&[]);
    b.finalize();
    module.define_function(id,&mut ctx)?;
    Ok(id)
}

struct Case {words:Vec<u16>,input:State,expected:State,ram_in:Ram,ram_out:Ram}
fn parse_ram(s:&str)->Result<Ram,Box<dyn std::error::Error>>{
    if s.len()!=RAM_SIZE*2 || !s.is_ascii(){return Err("invalid RAM encoding".into());}
    let mut ram=[0;RAM_SIZE];
    for(i,b)in ram.iter_mut().enumerate(){*b=u8::from_str_radix(&s[i*2..i*2+2],16)?;}
    Ok(ram)
}
fn parse(path: &str) -> Result<Vec<Case>,Box<dyn std::error::Error>> {
    let source=std::fs::read_to_string(path)?;
    if source.len()>32*1024*1024 { return Err("oracle file too large".into()); }
    let mut cases=Vec::new();
    for line in source.lines() {
        let mut it=line.split_whitespace();
        let n:usize=it.next().ok_or("missing length")?.parse()?;
        if !(1..=64).contains(&n) { return Err("invalid word count".into()); }
        let mut words=Vec::with_capacity(n);
        for _ in 0..n { words.push(u16::from_str_radix(it.next().ok_or("missing word")?,16)?); }
        let mut input=[0;17];
        let mut expected=[0;17];
        for v in input.iter_mut().chain(expected.iter_mut()) {
            *v=u32::from_str_radix(it.next().ok_or("missing state")?,16)?;
        }
        let ram_in=parse_ram(it.next().ok_or("missing input RAM")?)?;
        let ram_out=parse_ram(it.next().ok_or("missing output RAM")?)?;
        if it.next().is_some() || input[16]>1 || expected[16]>1 { return Err("invalid oracle row".into()); }
        cases.push(Case{words,input,expected,ram_in,ram_out});
    }
    if cases.is_empty() || cases.len()>100_000 { return Err("invalid oracle count".into()); }
    Ok(cases)
}
fn run(cases: &[Case]) -> Result<(),Box<dyn std::error::Error>> {
    let start=Instant::now();
    let mut builder=JITBuilder::new(default_libcall_names())?;
    builder.symbol("ray2dream_read",ram_read as *const u8);
    builder.symbol("ray2dream_write",ram_write as *const u8);
    let mut module=JITModule::new(builder);
    let mut sig=module.make_signature();
    sig.params.push(AbiParam::new(module.target_config().pointer_type()));
    sig.params.push(AbiParam::new(types::I32));
    sig.params.push(AbiParam::new(types::I32));
    sig.returns.push(AbiParam::new(types::I32));
    let read_id=module.declare_function("ray2dream_read",Linkage::Import,&sig)?;
    sig.returns.clear();
    sig.params.push(AbiParam::new(types::I32));
    let write_id=module.declare_function("ray2dream_write",Linkage::Import,&sig)?;
    let mut ids=BTreeMap::new();
    for case in cases {
        if !ids.contains_key(&case.words) {
            let id=compile(&mut module,&case.words,ids.len(),read_id,write_id)?;
            ids.insert(case.words.clone(),id);
        }
    }
    let rf=compile(&mut module,&[0x6122,0xe301],ids.len(),read_id,write_id)?;
    let wf=compile(&mut module,&[0x2122,0xe301],ids.len()+1,read_id,write_id)?;
    module.finalize_definitions()?;
    println!("Compiled {} unique blocks in {:.3} ms", ids.len(),start.elapsed().as_secs_f64()*1000.);
    let start=Instant::now();
    for (i,c) in cases.iter().enumerate() {
        let mut state=Machine{regs:c.input,ram:c.ram_in,fault:0};
        let f:Native=unsafe { std::mem::transmute(module.get_finalized_function(ids[&c.words])) };
        unsafe{f(&mut state);}
        if state.regs!=c.expected || state.ram!=c.ram_out || state.fault!=0{
            return Err(format!("case {i} words {:04x?}: got {:08x?}, expected {:08x?}, RAM match={}, fault={}",c.words,state.regs,c.expected,state.ram==c.ram_out,state.fault).into());
        }
    }
    println!("PASS: {} register/T/RAM comparisons in {:.3} ms",cases.len(),start.elapsed().as_secs_f64()*1000.);
    for(id,reg)in[(rf,2),(wf,1)]{
        let f:Native=unsafe{std::mem::transmute(module.get_finalized_function(id))};
        for addr in [0,RAM_BASE-1,RAM_BASE+61,RAM_BASE+64,u32::MAX]{
            let mut s=Machine{regs:[0;17],ram:[0xa5;RAM_SIZE],fault:0};
            s.regs[reg]=addr;
            let before=s.regs;
            unsafe{f(&mut s);}
            if s.fault!=1 || s.regs!=before || s.ram!=[0xa5;RAM_SIZE]{
                return Err("invalid guest memory access did not stop block safely".into());
            }
        }
    }
    println!("PASS: 10 out-of-range RAM accesses stopped without writeback or subsequent instruction");
    if compile(&mut module,&[0xffff],ids.len()+2,read_id,write_id).is_ok() { return Err("unsupported opcode accepted".into()); }
    println!("PASS: unsupported opcode rejected");
    Ok(())
}
fn self_test() -> Vec<Case> {
    let mut input=[0;17]; input[1]=0x7fff_ffff; input[2]=1;
    let mut expected=input;
    expected[1]=0x8000_0000; expected[3]=0xffff_ff80; expected[16]=1; expected[4]=1;
    vec![Case{words:vec![0x312c,0xe380,0x4310,0x7301,0x73ff,0x3317,0x0018,0x0429,0x0009],input,expected:{
        // e380: -128; dt: -129; +1 then -1 => -129; SETT overrides comparison.
        expected[3]=0xffff_ff7f; expected
    },ram_in:[0;RAM_SIZE],ram_out:[0;RAM_SIZE]}]
}
fn main() -> Result<(),Box<dyn std::error::Error>> {
    let arg=std::env::args().nth(1);
    if arg.as_deref()==Some("--help") {
        println!("ray2dream-cranelift-probe [--self-test | ORACLE.txt]"); return Ok(());
    }
    match arg.as_deref() { None|Some("--self-test")=>run(&self_test()), Some(path)=>run(&parse(path)?) }
}
