// SPDX-License-Identifier: GPL-2.0-only
// Experimental SH-4 basic blocks, including terminal branches. No game code or runtime integration.
use cranelift_codegen::ir::{types, AbiParam, InstBuilder, MemFlags, Value, condcodes::IntCC};
use cranelift_frontend::{FunctionBuilder, FunctionBuilderContext};
use cranelift_jit::{JITBuilder, JITModule};
use cranelift_module::{default_libcall_names, FuncId, Linkage, Module};
use std::collections::BTreeMap;
use std::time::Instant;

const STATE_WORDS:usize=71;
type State = [u32; STATE_WORDS]; // R0..R15, T, PC, PR, FR0..15, FPUL, FPSCR, XF0..15, GBR, MACH, MACL, SR (without cached T), VBR, SSR, SPC, DBR, SGR, R_BANK0..7, poll request.
const T:usize=16;
const PC:usize=17;
const PR:usize=18;
const GBR:usize=53;
const MACH:usize=54;
const MACL:usize=55;
const SR:usize=56;
const VBR:usize=57;
const SSR:usize=58;
const SPC:usize=59;
const DBR:usize=60;
const SGR:usize=61;
const BANK:usize=62;
const POLL:usize=70;
const RAM_BASE:u32=0x8c020000;
const RAM_SIZE:usize=64;
type Ram=[u8;RAM_SIZE];
#[repr(C)]
struct Machine { regs:State, ram:Ram, fault:u32, cycles:u64, action:u32, argument:u32 }
type Read=unsafe extern "C" fn(*mut Machine,u32,u32)->u32;
type Write=unsafe extern "C" fn(*mut Machine,u32,u32,u32);
type Service=unsafe extern "C" fn(*mut Machine,u32,u32,u32);
type Native=unsafe extern "C" fn(*mut Machine,Read,Write,Service);
// Every entry is bracketed, including synthetic tests, cached blocks and the C bridge.
unsafe fn invoke_native(f:Native,p:*mut Machine,read:Read,write:Write,service:Service){
    let _guard=host_fp::Guard::enter(unsafe{(*p).regs[fpu::FPSCR]});
    unsafe{f(p,read,write,service);}
}
mod aot;
#[cfg(test)]
mod session_cache;
#[cfg(not(test))]
#[cfg(not(target_arch="wasm32"))]
mod session_cache;
mod dispatch;
mod discovery;
mod fpu;
mod host_fp;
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
    if width==0{m.fault=3;return;}
    let Some(o)=ram_offset(addr,width) else{m.fault=1;return;};
    m.ram[o..o+width as usize].copy_from_slice(&val.to_le_bytes()[..width as usize]);
}
// Pure arithmetic service used by synthetic tests. FSCA requires the runtime table.
unsafe extern "C" fn ram_service(p:*mut Machine,op:u32,n:u32,m:u32){
    let s=unsafe{&mut *p};
    if n>=16||m>=16{ s.fault=5;return; }
    if op==2{host_fp::apply(s.regs[fpu::FPSCR]);return;}
    if op==0{
        let n=n as usize;let m=m as usize;
        let a=f32::from_bits(s.regs[fpu::FR]);
        let b=f32::from_bits(s.regs[fpu::FR+m]);
        let c=f32::from_bits(s.regs[fpu::FR+n]);
        s.regs[fpu::FR+n]=a.mul_add(b,c).to_bits();
    }else{s.fault=5;}
}
fn check_fault(b:&mut FunctionBuilder,p:Value,exit:cranelift_codegen::ir::Block){
    let f=b.ins().load(types::I32,MemFlags::new(),p,std::mem::offset_of!(Machine,fault) as i32);
    let next=b.create_block();
    b.ins().brif(f,exit,&[],next,&[]);
    b.switch_to_block(next);b.seal_block(next);
}

#[derive(Clone,Copy,Debug)]
enum Op { MovI, AddI, Mov, Add, Sub, And, Or, Xor, Not, Neg, Eq, Hs, Ge, Hi, Gt, Tst, Dt, MovT, ClrT, SetT, Nop, Shll, Shlr, Shar, Load(u32,bool), Store(u32,bool), StsPr, LdsPr, Fpu(fpu::Op), SwapB, SwapW, Xtrct, Ext(u32,bool), EqI, Pz, Pl, AndI, OrI, XorI, TstI, Shift(u8,bool), Rot(bool,bool), AddrMem(u32,bool,AddressMode), StcGbr, LdcGbr, PcLoad(u32), Mova, ByteLogic(u8), Special(usize,bool,bool), Carry(u8), Overflow(bool), VariableShift(bool), CmpStr, Mul(u8), ClrMac, DivInit(bool), DivStep, SetS(bool), StcSr, Mac(u32), FpMode(bool), FpWrite(bool), FpMem(bool,u8), SrWrite(bool), SrPush, Tas, Pref, CacheHint, Movca, FpService(u32) }
#[derive(Clone,Copy,Debug)]
enum AddressMode{IndexedR0,Disp4Long,Disp4R0,Gbr}
fn decode(w: u16) -> Result<Op,String> {
    use Op::*;
    if w&0xf00f==0xf00e{return Ok(FpService(0));}
    if w&0xf1ff==0xf0fd{return Ok(FpService(1));}
    if w==0xf3fd{return Ok(FpMode(false));}
    if w==0xfbfd{return Ok(FpMode(true));}
    match w&0xf00f {
        0xf006=>return Ok(FpMem(true,1)),0xf007=>return Ok(FpMem(false,1)),
        0xf008=>return Ok(FpMem(true,0)),0xf009=>return Ok(FpMem(true,2)),
        0xf00a=>return Ok(FpMem(false,0)),0xf00b=>return Ok(FpMem(false,2)),_=>{}
    }
    if w&0xf000==0xf000{return fpu::decode(w).map(Fpu);}
    match w&0xff00 {
        0x8000=>return Ok(AddrMem(1,false,AddressMode::Disp4R0)),
        0x8100=>return Ok(AddrMem(2,false,AddressMode::Disp4R0)),
        0x8400=>return Ok(AddrMem(1,true,AddressMode::Disp4R0)),
        0x8500=>return Ok(AddrMem(2,true,AddressMode::Disp4R0)),
        0xc000=>return Ok(AddrMem(1,false,AddressMode::Gbr)),
        0xc100=>return Ok(AddrMem(2,false,AddressMode::Gbr)),
        0xc200=>return Ok(AddrMem(4,false,AddressMode::Gbr)),
        0xc400=>return Ok(AddrMem(1,true,AddressMode::Gbr)),
        0xc500=>return Ok(AddrMem(2,true,AddressMode::Gbr)),
        0xc600=>return Ok(AddrMem(4,true,AddressMode::Gbr)),
        0xc700=>return Ok(Mova),
        0xcc00=>return Ok(ByteLogic(0)),0xcd00=>return Ok(ByteLogic(1)),
        0xce00=>return Ok(ByteLogic(2)),0xcf00=>return Ok(ByteLogic(3)),
        0x8800=>return Ok(EqI),0xc800=>return Ok(TstI),0xc900=>return Ok(AndI),
        0xca00=>return Ok(XorI),0xcb00=>return Ok(OrI),_=>{}
    }
    let bank=BANK+((w>>4)&7)as usize;
    match w&0xf08f{
        0x0082=>return Ok(Special(bank,false,false)),
        0x408e=>return Ok(Special(bank,true,false)),
        0x4083=>return Ok(Special(bank,false,true)),
        0x4087=>return Ok(Special(bank,true,true)),
        _=>{}
    }
    let op = match w {
        0x0009 => Nop, 0x0008 => ClrT, 0x0018 => SetT, 0x0028=>ClrMac,0x0019=>DivInit(false),0x0048=>SetS(false),0x0058=>SetS(true),
        _ => match w & 0xf000 {
            0xe000 => MovI, 0x7000 => AddI,
            0x9000=>PcLoad(2),0xd000=>PcLoad(4),
            0x1000=>AddrMem(4,false,AddressMode::Disp4Long),
            0x5000=>AddrMem(4,true,AddressMode::Disp4Long),
            _ => match w & 0xf00f {
                0x0004=>AddrMem(1,false,AddressMode::IndexedR0),
                0x0005=>AddrMem(2,false,AddressMode::IndexedR0),
                0x0006=>AddrMem(4,false,AddressMode::IndexedR0),
                0x000c=>AddrMem(1,true,AddressMode::IndexedR0),
                0x000d=>AddrMem(2,true,AddressMode::IndexedR0),
                0x000e=>AddrMem(4,true,AddressMode::IndexedR0),
                0x2007=>DivInit(true),0x3004=>DivStep,
                0x000f=>Mac(4),0x400f=>Mac(2),
                0x300e=>Carry(0),0x300a=>Carry(1),0x600a=>Carry(2),
                0x300f=>Overflow(false),0x300b=>Overflow(true),
                0x400c=>VariableShift(true),0x400d=>VariableShift(false),
                0x200c=>CmpStr,
                0x0007=>Mul(0),0x200e=>Mul(1),0x200f=>Mul(2),
                0x3005=>Mul(3),0x300d=>Mul(4),
                0x6003 => Mov, 0x300c => Add, 0x3008 => Sub,
                0x2009 => And, 0x200b => Or, 0x200a => Xor,
                0x6007 => Not, 0x600b => Neg, 0x3000 => Eq,
                0x3002 => Hs, 0x3003 => Ge, 0x3006 => Hi, 0x3007 => Gt,
                0x2008 => Tst, 0x200d=>Xtrct,
                0x6008=>SwapB,0x6009=>SwapW,0x600c=>Ext(8,false),0x600d=>Ext(16,false),
                0x600e=>Ext(8,true),0x600f=>Ext(16,true),
                0x6000 => Load(1,false), 0x6001 => Load(2,false), 0x6002 => Load(4,false),
                0x6004 => Load(1,true), 0x6005 => Load(2,true), 0x6006 => Load(4,true),
                0x2000 => Store(1,false), 0x2001 => Store(2,false), 0x2002 => Store(4,false),
                0x2004 => Store(1,true), 0x2005 => Store(2,true), 0x2006 => Store(4,true),
                _ => match w & 0xf0ff {
                    0x0083=>Pref,0x0093|0x00a3|0x00b3=>CacheHint,0x00c3=>Movca,
                    0x400e=>SrWrite(false),0x4007=>SrWrite(true),0x4003=>SrPush,0x401b=>Tas,
                    0x0002=>StcSr,0x0012=>StcGbr,0x401e=>LdcGbr,
                    0x0022=>Special(VBR,false,false),0x402e=>Special(VBR,true,false),
                    0x4023=>Special(VBR,false,true),0x4027=>Special(VBR,true,true),
                    0x0032=>Special(SSR,false,false),0x403e=>Special(SSR,true,false),
                    0x4033=>Special(SSR,false,true),0x4037=>Special(SSR,true,true),
                    0x0042=>Special(SPC,false,false),0x404e=>Special(SPC,true,false),
                    0x4043=>Special(SPC,false,true),0x4047=>Special(SPC,true,true),
                    0x00fa=>Special(DBR,false,false),0x40fa=>Special(DBR,true,false),
                    0x40f2=>Special(DBR,false,true),0x40f6=>Special(DBR,true,true),
                    0x003a=>Special(SGR,false,false),0x4032=>Special(SGR,false,true),
                    0x000a=>Special(MACH,false,false),0x400a=>Special(MACH,true,false),
                    0x001a=>Special(MACL,false,false),0x401a=>Special(MACL,true,false),
                    0x4002=>Special(MACH,false,true),0x4006=>Special(MACH,true,true),
                    0x4012=>Special(MACL,false,true),0x4016=>Special(MACL,true,true),
                    0x006a=>Special(fpu::FPSCR,false,false),0x406a=>FpWrite(false),
                    0x4062=>Special(fpu::FPSCR,false,true),0x4066=>FpWrite(true),
                    0x005a=>Special(35,false,false),0x405a=>Special(35,true,false),
                    0x4022=>Special(PR,false,true),0x4026=>Special(PR,true,true),
                    0x4013=>Special(GBR,false,true),0x4017=>Special(GBR,true,true),
                    0x4052=>Special(35,false,true),0x4056=>Special(35,true,true),
                    0x4010 => Dt, 0x0029 => MovT, 0x002a => StsPr, 0x402a => LdsPr,
                    0x4000|0x4020 => Shll, 0x4001 => Shlr, 0x4021 => Shar,
                    0x4011=>Pz,0x4015=>Pl,
                    0x4008=>Shift(2,true),0x4018=>Shift(8,true),0x4028=>Shift(16,true),
                    0x4009=>Shift(2,false),0x4019=>Shift(8,false),0x4029=>Shift(16,false),
                    0x4004=>Rot(true,false),0x4005=>Rot(false,false),
                    0x4024=>Rot(true,true),0x4025=>Rot(false,true),
                    _ => return Err(format!("unsupported SH-4 word {w:04x}")),
                }
            }
        }
    };
    Ok(op)
}
#[derive(Clone,Copy,Debug)]
enum Branch { Cond{on_t:bool,delayed:bool}, Relative{link:bool}, Register{relative:bool,link:bool}, Return, Rte, Trap, Sleep }
impl Branch {
    fn delayed(self)->bool { !matches!(self, Self::Cond{delayed:false,..}|Self::Trap|Self::Sleep) }
}
fn branch(w:u16)->Option<Branch>{
    use Branch::*;
    match w&0xff00 {
        0x8900=>return Some(Cond{on_t:true,delayed:false}),
        0x8b00=>return Some(Cond{on_t:false,delayed:false}),
        0x8d00=>return Some(Cond{on_t:true,delayed:true}),
        0x8f00=>return Some(Cond{on_t:false,delayed:true}),
        _=>{}
    }
    match w&0xf000 {
        0xa000=>return Some(Relative{link:false}),
        0xb000=>return Some(Relative{link:true}),
        _=>{}
    }
    if w==0x000b{return Some(Return);}
    if w==0x002b{return Some(Rte);}
    if w==0x001b{return Some(Sleep);}
    if w&0xff00==0xc300{return Some(Trap);}
    match w&0xf0ff {
        0x0023=>Some(Register{relative:true,link:false}),
        0x0003=>Some(Register{relative:true,link:true}),
        0x402b=>Some(Register{relative:false,link:false}),
        0x400b=>Some(Register{relative:false,link:true}),
        _=>None
    }
}
fn add_cycles(b:&mut FunctionBuilder,p:Value,count:Value){
    let off=std::mem::offset_of!(Machine,cycles) as i32;
    let old=b.ins().load(types::I64,MemFlags::new(),p,off);
    let next=b.ins().iadd(old,count);
    b.ins().store(MemFlags::new(),next,p,off);
}
fn branch_target(b:&mut FunctionBuilder,p:Value,pc:Value,w:u16,op:Branch)->Value{
    use Branch::*;
    let next=b.ins().iadd_imm(pc,4);
    // Capture condition/target before the delay slot. Calls publish PR before that slot.
    match op {
        Cond{on_t,delayed}=>{
            let t=get(b,p,T);
            let take=b.ins().icmp_imm(if on_t{IntCC::NotEqual}else{IntCC::Equal},t,0);
            let dest=b.ins().iadd_imm(next,(w as u8 as i8 as i64)*2);
            let fall=b.ins().iadd_imm(pc,if delayed{4}else{2});
            if !delayed{
                let extra=b.ins().uextend(types::I64,take);
                add_cycles(b,p,extra);
            }
            b.ins().select(take,dest,fall)
        }
        Relative{link}=>{
            let disp=(((w<<4) as i16)>>4) as i64;
            let dest=b.ins().iadd_imm(next,disp*2);
            if link{put(b,p,PR,next);}
            dest
        }
        Register{relative,link}=>{
            let target=get(b,p,((w>>8)&15)as usize);
            let dest=if relative{b.ins().iadd(next,target)}else{target};
            if link{put(b,p,PR,next);}
            dest
        }
        Return=>get(b,p,PR),
        Rte|Trap|Sleep=>pc,
    }
}
fn get(b: &mut FunctionBuilder, p: Value, r: usize) -> Value {
    b.ins().load(types::I32, MemFlags::new(), p, (r*4) as i32)
}
fn put(b: &mut FunctionBuilder, p: Value, r: usize, v: Value) {
    b.ins().store(MemFlags::new(), v, p, (r*4) as i32);
}
// Mirror the reference SR transition, including the request to poll interrupts.
// The synthetic dispatcher does not deliver interrupts.
fn write_sr(b:&mut FunctionBuilder,p:Value,value:Value){
    let old=get(b,p,SR);
    let delta=b.ins().bxor(old,value);
    let rb=b.ins().band_imm(delta,0x20000000);
    let changed=b.ins().icmp_imm(IntCC::NotEqual,rb,0);
    let swap=b.create_block();let done=b.create_block();
    b.ins().brif(changed,swap,&[],done,&[]);
    b.switch_to_block(swap);b.seal_block(swap);
    for i in 0..8{
        let front=get(b,p,i);let back=get(b,p,BANK+i);
        put(b,p,i,back);put(b,p,BANK+i,front);
    }
    b.ins().jump(done,&[]);
    b.switch_to_block(done);b.seal_block(done);
    let irq=b.ins().band_imm(delta,0x100000f0);
    let requested=b.ins().icmp_imm(IntCC::NotEqual,irq,0);
    let requested=b.ins().uextend(types::I32,requested);
    let pending=get(b,p,POLL);
    let pending=b.ins().bor(pending,requested);
    put(b,p,POLL,pending);
    let sr=b.ins().band_imm(value,0x700083f2);
    let t=b.ins().band_imm(value,1);
    put(b,p,SR,sr);put(b,p,T,t);
}
fn lower(ctx:&mut cranelift_codegen::Context, words:&[u16], ptr:cranelift_codegen::ir::Type) -> Result<(),Box<dyn std::error::Error>> {
    use Op::*;
    if words.is_empty() || words.len() > 64 { return Err("invalid block length".into()); }
    // A block may end in a single control transfer, with its one delay slot if required.
    // Reject malformed blocks before declaring any native function.
    let mut decoded=Vec::with_capacity(words.len());
    let mut terminal=false;
    for (i,&w) in words.iter().enumerate(){
        if let Some(op)=branch(w){
            if terminal || i+(if op.delayed(){2}else{1})!=words.len(){
                return Err("branch must terminate the block with exactly its required slot".into());
            }
            terminal=true;
            decoded.push(None);
        }else{
            let op=decode(w)?;
            // Hardware PC-relative semantics in delay slots require a separate validation.
            if terminal&&matches!(op,PcLoad(_)|Mova){return Err("PC-relative delay slot not supported yet".into());}
            decoded.push(Some(op));
        }
    }
    // Pass host callbacks at execution time; never embed their addresses in cached code.
    for _ in 0..4{ctx.func.signature.params.push(AbiParam::new(ptr));}
    let mut read_sig=cranelift_codegen::ir::Signature::new(ctx.func.signature.call_conv);
    read_sig.params.extend([AbiParam::new(ptr),AbiParam::new(types::I32),AbiParam::new(types::I32)]);
    read_sig.returns.push(AbiParam::new(types::I32));
    let mut write_sig=read_sig.clone();
    write_sig.returns.clear();
    write_sig.params.push(AbiParam::new(types::I32));
    let mut fbc = FunctionBuilderContext::new();
    let mut b = FunctionBuilder::new(&mut ctx.func, &mut fbc);
    let entry = b.create_block();
    let fault_exit=b.create_block();
    b.append_block_params_for_function_params(entry);
    b.switch_to_block(entry);
    b.seal_block(entry);
    let p = b.block_params(entry)[0];
    let read_ptr=b.block_params(entry)[1];
    let write_ptr=b.block_params(entry)[2];
    let service_ptr=b.block_params(entry)[3];
    let rd=b.import_signature(read_sig);
    let wr=b.import_signature(write_sig);
    let start_pc=get(&mut b,p,PC);
    let mut exit_pc=None;
    let mut exit_action=None;
    for (i,(&word, op)) in words.iter().zip(decoded).enumerate() {
        let pc=b.ins().iadd_imm(start_pc,(i*2) as i64);
        put(&mut b,p,PC,pc);
        let one=b.ins().iconst(types::I64,1);
        add_cycles(&mut b,p,one);
        let Some(op)=op else{
            let flow=branch(word).unwrap();
            exit_pc=Some(branch_target(&mut b,p,pc,word,flow));
            exit_action=match flow{
                Branch::Rte=>Some((1,0)),Branch::Trap=>Some((2,word as u8 as u32)),
                Branch::Sleep=>Some((3,0)),_=>None
            };
            continue;
        };
        let n = ((word >> 8)&15) as usize;
        let m = ((word >> 4)&15) as usize;
        let imm = word as u8 as i8 as i64;
        let a = get(&mut b,p,n);
        let x = get(&mut b,p,m);
        let v = match op {
            FpMem(load,mode)=>{
                let fpscr=get(&mut b,p,fpu::FPSCR);
                fpu::guard_mode(&mut b,p,fpscr,fault_exit);
                let sz=b.ins().band_imm(fpscr,fpu::SZ_MODE);
                let is_pair=b.ins().icmp_imm(IntCC::NotEqual,sz,0);
                let pair=b.create_block();let single=b.create_block();let done=b.create_block();
                b.ins().brif(is_pair,pair,&[],single,&[]);
                for (block,wide) in [(pair,true),(single,false)]{
                    b.switch_to_block(block);b.seal_block(block);
                    let width=if wide{8}else{4};
                    let gpr=if load{m}else{n};
                    let fp_field=if load{n}else{m};
                    let fp=if wide{fpu::pair_index(fp_field)}else{fpu::FR+fp_field};
                    let base=get(&mut b,p,gpr);
                    let addr=if mode==1{
                        let r0=get(&mut b,p,0);b.ins().iadd(base,r0)
                    }else if mode==2&&!load{b.ins().iadd_imm(base,-width)}else{base};
                    let word_width=b.ins().iconst(types::I32,4);
                    if load{
                        let call=b.ins().call_indirect(rd,read_ptr,&[p,addr,word_width]);
                        let hi=b.inst_results(call)[0];
                        check_fault(&mut b,p,fault_exit);
                        if wide{
                            let second=b.ins().iadd_imm(addr,4);
                            let call=b.ins().call_indirect(rd,read_ptr,&[p,second,word_width]);
                            let lo=b.inst_results(call)[0];
                            check_fault(&mut b,p,fault_exit);
                            put(&mut b,p,fp+1,lo);
                        }
                        put(&mut b,p,fp,hi);
                        if mode==2{let next=b.ins().iadd_imm(base,width);put(&mut b,p,gpr,next);}
                    }else{
                        // A second-word fault may leave a partial store.
                        if mode==2{put(&mut b,p,gpr,addr);}
                        let hi=get(&mut b,p,fp);
                        b.ins().call_indirect(wr,write_ptr,&[p,addr,word_width,hi]);
                        check_fault(&mut b,p,fault_exit);
                        if wide{
                            let second=b.ins().iadd_imm(addr,4);
                            let lo=get(&mut b,p,fp+1);
                            b.ins().call_indirect(wr,write_ptr,&[p,second,word_width,lo]);
                            check_fault(&mut b,p,fault_exit);
                        }
                    }
                    b.ins().jump(done,&[]);
                }
                b.switch_to_block(done);b.seal_block(done);
                continue;
            }
            FpService(kind)=>{
                let fpscr=get(&mut b,p,fpu::FPSCR);
                fpu::guard_mode(&mut b,p,fpscr,fault_exit);
                let pr=b.ins().band_imm(fpscr,1<<19);
                let supported=b.ins().icmp_imm(IntCC::Equal,pr,0);
                let yes=b.create_block();let no=b.create_block();
                b.ins().brif(supported,yes,&[],no,&[]);
                b.switch_to_block(no);b.seal_block(no);
                let fault=b.ins().iconst(types::I32,2);
                b.ins().store(MemFlags::new(),fault,p,std::mem::offset_of!(Machine,fault) as i32);
                b.ins().jump(fault_exit,&[]);
                b.switch_to_block(yes);b.seal_block(yes);
                let op=b.ins().iconst(types::I32,kind as i64);
                let dst=b.ins().iconst(types::I32,n as i64);
                let src=b.ins().iconst(types::I32,m as i64);
                b.ins().call_indirect(wr,service_ptr,&[p,op,dst,src]);
                check_fault(&mut b,p,fault_exit);continue;
            }
            Fpu(op)=>{fpu::emit(&mut b,p,n,m,op,fault_exit);continue;}
            FpMode(bank)=>{
                let old=get(&mut b,p,fpu::FPSCR);
                let next=b.ins().bxor_imm(old,if bank{fpu::FR_MODE}else{fpu::SZ_MODE});
                fpu::set_mode(&mut b,p,next,fault_exit);continue;
            }
            FpWrite(stack)=>{
                let value=if stack{
                    let width=b.ins().iconst(types::I32,4);
                    let call=b.ins().call_indirect(rd,read_ptr,&[p,a,width]);
                    let raw=b.inst_results(call)[0];
                    check_fault(&mut b,p,fault_exit);
                    raw
                }else{a};
                fpu::set_mode(&mut b,p,value,fault_exit);
                // LDS FPSCR may change the host rounding/flush mode within this block.
                let service=b.ins().iconst(types::I32,2);
                let zero=b.ins().iconst(types::I32,0);
                b.ins().call_indirect(wr,service_ptr,&[p,service,zero,zero]);
                check_fault(&mut b,p,fault_exit);
                if stack{
                    let next=b.ins().iadd_imm(a,4);
                    put(&mut b,p,n,next);
                }
                continue;
            }
            SwapB=>{
                let hi=b.ins().band_imm(x,0xffff0000u32 as i32 as i64);
                let lo=b.ins().band_imm(x,255);
                let lo=b.ins().ishl_imm(lo,8);
                let mid=b.ins().ushr_imm(x,8);
                let mid=b.ins().band_imm(mid,255);
                let pair=b.ins().bor(lo,mid);
                b.ins().bor(hi,pair)
            }
            SwapW=>{
                let lo=b.ins().ishl_imm(x,16);
                let hi=b.ins().ushr_imm(x,16);
                b.ins().bor(lo,hi)
            }
            Xtrct=>{
                let hi=b.ins().ishl_imm(x,16);
                let lo=b.ins().ushr_imm(a,16);
                b.ins().bor(hi,lo)
            }
            Ext(width,signed)=>{
                let ty=if width==8{types::I8}else{types::I16};
                let v=b.ins().ireduce(ty,x);
                if signed{b.ins().sextend(types::I32,v)}else{b.ins().uextend(types::I32,v)}
            }
            EqI|Pz|Pl=>{
                let flag=match op{
                    EqI=>{let r0=get(&mut b,p,0);b.ins().icmp_imm(IntCC::Equal,r0,imm)}
                    Pz=>b.ins().icmp_imm(IntCC::SignedGreaterThanOrEqual,a,0),
                    _=>b.ins().icmp_imm(IntCC::SignedGreaterThan,a,0),
                };
                let t=b.ins().uextend(types::I32,flag);
                put(&mut b,p,T,t);continue;
            }
            AndI|OrI|XorI|TstI=>{
                let r0=get(&mut b,p,0);
                let u=word as u8 as i64;
                let v=match op{
                    AndI|TstI=>b.ins().band_imm(r0,u),
                    OrI=>b.ins().bor_imm(r0,u),
                    _=>b.ins().bxor_imm(r0,u),
                };
                if matches!(op,TstI){
                    let flag=b.ins().icmp_imm(IntCC::Equal,v,0);
                    let t=b.ins().uextend(types::I32,flag);
                    put(&mut b,p,T,t);
                }else{put(&mut b,p,0,v);}
                continue;
            }
            Shift(bits,left)=>{
                if left{b.ins().ishl_imm(a,bits as i64)}else{b.ins().ushr_imm(a,bits as i64)}
            }
            Rot(left,through_t)=>{
                let outgoing=if left{b.ins().ushr_imm(a,31)}else{b.ins().band_imm(a,1)};
                let incoming=if through_t{get(&mut b,p,T)}else{outgoing};
                let shifted=if left{b.ins().ishl_imm(a,1)}else{b.ins().ushr_imm(a,1)};
                let insert=if left{incoming}else{b.ins().ishl_imm(incoming,31)};
                put(&mut b,p,T,outgoing);
                b.ins().bor(shifted,insert)
            }
            SrWrite(stack)=>{
                let value=if stack{
                    let width=b.ins().iconst(types::I32,4);
                    let call=b.ins().call_indirect(rd,read_ptr,&[p,a,width]);
                    let raw=b.inst_results(call)[0];
                    check_fault(&mut b,p,fault_exit);
                    raw
                }else{a};
                write_sr(&mut b,p,value);
                if stack{
                    // The interpreter increments the active register after the bank swap.
                    let active=get(&mut b,p,n);
                    let next=b.ins().iadd_imm(active,4);
                    put(&mut b,p,n,next);
                }
                continue;
            }
            SrPush=>{
                let addr=b.ins().iadd_imm(a,-4);
                let sr=get(&mut b,p,SR);
                let t=get(&mut b,p,T);
                let value=b.ins().bor(sr,t);
                let width=b.ins().iconst(types::I32,4);
                put(&mut b,p,n,addr);
                b.ins().call_indirect(wr,write_ptr,&[p,addr,width,value]);
                check_fault(&mut b,p,fault_exit);
                continue;
            }
            CacheHint=>continue, // The reference runtime models OCBI/OCBP/OCBWB as no-ops.
            Pref=>{
                // PREF in the SH-4 store queue window has device effects.
                // Width zero denotes a store-queue flush service.
                let region=b.ins().band_imm(a,0xfc000000u32 as i32 as i64);
                let is_sq=b.ins().icmp_imm(IntCC::Equal,region,0xe0000000u32 as i32 as i64);
                let unsupported=b.create_block();let next=b.create_block();
                b.ins().brif(is_sq,unsupported,&[],next,&[]);
                b.switch_to_block(unsupported);b.seal_block(unsupported);
                let zero=b.ins().iconst(types::I32,0);
                b.ins().call_indirect(wr,write_ptr,&[p,a,zero,zero]);
                check_fault(&mut b,p,fault_exit);
                b.ins().jump(next,&[]);
                b.switch_to_block(next);b.seal_block(next);
                continue;
            }
            Movca=>{
                let value=get(&mut b,p,0);
                let width=b.ins().iconst(types::I32,4);
                b.ins().call_indirect(wr,write_ptr,&[p,a,width,value]);
                check_fault(&mut b,p,fault_exit);
                continue;
            }
            Tas=>{
                // Single-threaded synthetic RAM only; no bus atomicity claim.
                let width=b.ins().iconst(types::I32,1);
                let call=b.ins().call_indirect(rd,read_ptr,&[p,a,width]);
                let raw=b.inst_results(call)[0];
                check_fault(&mut b,p,fault_exit);
                let zero=b.ins().icmp_imm(IntCC::Equal,raw,0);
                let t=b.ins().uextend(types::I32,zero);
                let value=b.ins().bor_imm(raw,128);
                put(&mut b,p,T,t);
                b.ins().call_indirect(wr,write_ptr,&[p,a,width,value]);
                check_fault(&mut b,p,fault_exit);
                continue;
            }
            StcSr=>{
                let sr=get(&mut b,p,SR);
                let t=get(&mut b,p,T);
                b.ins().bor(sr,t)
            }
            SetS(set)=>{
                let sr=get(&mut b,p,SR);
                let sr=if set{b.ins().bor_imm(sr,2)}else{b.ins().band_imm(sr,-3)};
                put(&mut b,p,SR,sr);continue;
            }
            DivInit(signed)=>{
                let sr=get(&mut b,p,SR);
                let cleared=b.ins().band_imm(sr,!0x300i64);
                if signed{
                    let q=b.ins().ushr_imm(a,31);
                    let mm=b.ins().ushr_imm(x,31);
                    let qbit=b.ins().ishl_imm(q,8);
                    let mbit=b.ins().ishl_imm(mm,9);
                    let qm=b.ins().bor(qbit,mbit);
                    let sr=b.ins().bor(cleared,qm);
                    let t=b.ins().bxor(q,mm);
                    put(&mut b,p,SR,sr);put(&mut b,p,T,t);
                }else{
                    let zero=b.ins().iconst(types::I32,0);
                    put(&mut b,p,SR,cleared);put(&mut b,p,T,zero);
                }
                continue;
            }
            DivStep=>{
                let sr=get(&mut b,p,SR);
                let old_q=b.ins().ushr_imm(sr,8);
                let old_q=b.ins().band_imm(old_q,1);
                let mm=b.ins().ushr_imm(sr,9);
                let mm=b.ins().band_imm(mm,1);
                let q=b.ins().ushr_imm(a,31);
                let t=get(&mut b,p,T);
                let shifted=b.ins().ishl_imm(a,1);
                let tmp=b.ins().bor(shifted,t);
                let same=b.ins().icmp(IntCC::Equal,old_q,mm);
                let sub=b.ins().isub(tmp,x);
                let add=b.ins().iadd(tmp,x);
                let borrow=b.ins().icmp(IntCC::UnsignedGreaterThan,sub,tmp);
                let carry=b.ins().icmp(IntCC::UnsignedLessThan,add,tmp);
                let result=b.ins().select(same,sub,add);
                let flag=b.ins().select(same,borrow,carry);
                let flag=b.ins().uextend(types::I32,flag);
                // Oracle truth table: new Q = carry/borrow XOR shifted-out sign XOR M.
                let q=b.ins().bxor(q,flag);
                let q=b.ins().bxor(q,mm);
                let new_t=b.ins().icmp(IntCC::Equal,q,mm);
                let new_t=b.ins().uextend(types::I32,new_t);
                let sr=b.ins().band_imm(sr,!0x100i64);
                let qbit=b.ins().ishl_imm(q,8);
                let sr=b.ins().bor(sr,qbit);
                put(&mut b,p,SR,sr);put(&mut b,p,T,new_t);
                result
            }
            Mac(width)=>{
                let w=b.ins().iconst(types::I32,width as i64);
                let call=b.ins().call_indirect(rd,read_ptr,&[p,a,w]);
                let av=b.inst_results(call)[0];
                check_fault(&mut b,p,fault_exit);
                let next=b.ins().iadd_imm(a,width as i64);
                put(&mut b,p,n,next);
                // The second read observes the first increment if Rn==Rm.
                let addr=if n==m{next}else{x};
                let call=b.ins().call_indirect(rd,read_ptr,&[p,addr,w]);
                let bv=b.inst_results(call)[0];
                check_fault(&mut b,p,fault_exit);
                let next=b.ins().iadd_imm(addr,width as i64);
                put(&mut b,p,m,next);
                let av=if width==2{let v=b.ins().ireduce(types::I16,av);b.ins().sextend(types::I64,v)}else{b.ins().sextend(types::I64,av)};
                let bv=if width==2{let v=b.ins().ireduce(types::I16,bv);b.ins().sextend(types::I64,v)}else{b.ins().sextend(types::I64,bv)};
                let prod=b.ins().imul(av,bv);
                let hi=get(&mut b,p,MACH);let lo=get(&mut b,p,MACL);
                let hi64=b.ins().uextend(types::I64,hi);
                let hi64=b.ins().ishl_imm(hi64,32);
                let lo64=b.ins().uextend(types::I64,lo);
                let acc=b.ins().bor(hi64,lo64);
                let normal=b.ins().iadd(acc,prod);
                let sr=get(&mut b,p,SR);
                let s=b.ins().band_imm(sr,2);
                let saturate=b.ins().icmp_imm(IntCC::NotEqual,s,0);
                let (sat_hi,sat_lo)=if width==4{
                    let acc=b.ins().ishl_imm(acc,16);
                    let acc=b.ins().sshr_imm(acc,16);
                    let sum=b.ins().iadd(acc,prod);
                    let min=b.ins().iconst(types::I64,-(1i64<<47));
                    let max=b.ins().iconst(types::I64,(1i64<<47)-1);
                    let below=b.ins().icmp(IntCC::SignedLessThan,sum,min);
                    let above=b.ins().icmp(IntCC::SignedGreaterThan,sum,max);
                    let clamped=b.ins().select(below,min,sum);
                    let clamped=b.ins().select(above,max,clamped);
                    let high=b.ins().ushr_imm(clamped,32);
                    (b.ins().ireduce(types::I32,high),b.ins().ireduce(types::I32,clamped))
                }else{
                    let acc=b.ins().sextend(types::I64,lo);
                    let sum=b.ins().iadd(acc,prod);
                    let min=b.ins().iconst(types::I64,i32::MIN as i64);
                    let max=b.ins().iconst(types::I64,i32::MAX as i64);
                    let below=b.ins().icmp(IntCC::SignedLessThan,sum,min);
                    let above=b.ins().icmp(IntCC::SignedGreaterThan,sum,max);
                    let clamped=b.ins().select(below,min,sum);
                    let clamped=b.ins().select(above,max,clamped);
                    let overflow=b.ins().bor(below,above);
                    let overflow=b.ins().uextend(types::I32,overflow);
                    (b.ins().bor(hi,overflow),b.ins().ireduce(types::I32,clamped))
                };
                let normal_hi=b.ins().ushr_imm(normal,32);
                let normal_hi=b.ins().ireduce(types::I32,normal_hi);
                let normal_lo=b.ins().ireduce(types::I32,normal);
                let hi=b.ins().select(saturate,sat_hi,normal_hi);
                let lo=b.ins().select(saturate,sat_lo,normal_lo);
                put(&mut b,p,MACH,hi);put(&mut b,p,MACL,lo);continue;
            }
            Carry(kind)=>{
                let t=get(&mut b,p,T);
                let lhs=if kind==2{b.ins().iconst(types::I32,0)}else{a};
                let tmp=if kind==0{b.ins().iadd(lhs,x)}else{b.ins().isub(lhs,x)};
                let result=if kind==0{b.ins().iadd(tmp,t)}else{b.ins().isub(tmp,t)};
                let c1=if kind==0{
                    b.ins().icmp(IntCC::UnsignedLessThan,tmp,lhs)
                }else{b.ins().icmp(IntCC::UnsignedLessThan,lhs,tmp)};
                let c2=if kind==0{
                    b.ins().icmp(IntCC::UnsignedLessThan,result,tmp)
                }else{b.ins().icmp(IntCC::UnsignedLessThan,tmp,result)};
                let flag=b.ins().bor(c1,c2);
                let flag=b.ins().uextend(types::I32,flag);
                put(&mut b,p,T,flag);
                result
            }
            Overflow(sub)=>{
                let result=if sub{b.ins().isub(a,x)}else{b.ins().iadd(a,x)};
                let signs=b.ins().bxor(a,x);
                let signs=if sub{signs}else{b.ins().bnot(signs)};
                let changed=b.ins().bxor(a,result);
                let overflow=b.ins().band(signs,changed);
                let flag=b.ins().ushr_imm(overflow,31);
                put(&mut b,p,T,flag);
                result
            }
            VariableShift(arithmetic)=>{
                let negative=b.ins().icmp_imm(IntCC::SignedLessThan,x,0);
                let count=b.ins().band_imm(x,31);
                let left=b.ins().ishl(a,count);
                let neg_count=b.ins().ineg(count);
                let right=if arithmetic{b.ins().sshr(a,neg_count)}else{b.ins().ushr(a,neg_count)};
                let full=if arithmetic{b.ins().sshr_imm(a,31)}else{b.ins().iconst(types::I32,0)};
                let zero=b.ins().icmp_imm(IntCC::Equal,count,0);
                let right=b.ins().select(zero,full,right);
                b.ins().select(negative,right,left)
            }
            CmpStr=>{
                let diff=b.ins().bxor(a,x);
                let mut found=b.ins().iconst(types::I8,0);
                for i in 0..4{
                    let byte=b.ins().ushr_imm(diff,i*8);
                    let byte=b.ins().ireduce(types::I8,byte);
                    let eq=b.ins().icmp_imm(IntCC::Equal,byte,0);
                    found=b.ins().bor(found,eq);
                }
                let flag=b.ins().uextend(types::I32,found);
                put(&mut b,p,T,flag);continue;
            }
            Mul(kind)=>{
                let (lhs,rhs)=match kind{
                    1|2=>{
                        let lhs=b.ins().ireduce(types::I16,a);
                        let rhs=b.ins().ireduce(types::I16,x);
                        if kind==1{
                            (b.ins().uextend(types::I32,lhs),b.ins().uextend(types::I32,rhs))
                        }else{
                            (b.ins().sextend(types::I32,lhs),b.ins().sextend(types::I32,rhs))
                        }
                    }
                    3=>(b.ins().uextend(types::I64,a),b.ins().uextend(types::I64,x)),
                    4=>(b.ins().sextend(types::I64,a),b.ins().sextend(types::I64,x)),
                    _=>(a,x)
                };
                let product=b.ins().imul(lhs,rhs);
                if kind>=3{
                    let high=b.ins().ushr_imm(product,32);
                    let high=b.ins().ireduce(types::I32,high);
                    let low=b.ins().ireduce(types::I32,product);
                    put(&mut b,p,MACH,high);put(&mut b,p,MACL,low);
                }else{put(&mut b,p,MACL,product);}
                continue;
            }
            ClrMac=>{
                let zero=b.ins().iconst(types::I32,0);
                put(&mut b,p,MACH,zero);put(&mut b,p,MACL,zero);continue;
            }
            PcLoad(width)=>{
                let base=if width==4{b.ins().band_imm(pc,-4)}else{pc};
                let addr=b.ins().iadd_imm(base,4+word as u8 as i64*width as i64);
                let w=b.ins().iconst(types::I32,width as i64);
                let call=b.ins().call_indirect(rd,read_ptr,&[p,addr,w]);
                let raw=b.inst_results(call)[0];
                check_fault(&mut b,p,fault_exit);
                if width==2{let val=b.ins().ireduce(types::I16,raw);b.ins().sextend(types::I32,val)}else{raw}
            }
            Mova=>{
                let aligned=b.ins().band_imm(pc,-4);
                let addr=b.ins().iadd_imm(aligned,4+(word as u8 as i64)*4);
                put(&mut b,p,0,addr);continue;
            }
            ByteLogic(kind)=>{
                let r0=get(&mut b,p,0);
                let gbr=get(&mut b,p,GBR);
                let addr=b.ins().iadd(gbr,r0);
                let w=b.ins().iconst(types::I32,1);
                let call=b.ins().call_indirect(rd,read_ptr,&[p,addr,w]);
                let raw=b.inst_results(call)[0];
                check_fault(&mut b,p,fault_exit);
                let imm=word as u8 as i64;
                let val=match kind{
                    0|1=>b.ins().band_imm(raw,imm),
                    2=>b.ins().bxor_imm(raw,imm),
                    _=>b.ins().bor_imm(raw,imm)
                };
                if kind==0{
                    let flag=b.ins().icmp_imm(IntCC::Equal,val,0);
                    let t=b.ins().uextend(types::I32,flag);
                    put(&mut b,p,T,t);
                }else{
                    b.ins().call_indirect(wr,write_ptr,&[p,addr,w,val]);
                    check_fault(&mut b,p,fault_exit);
                }
                continue;
            }
            Special(reg,load,stack)=>{
                if !stack{
                    if load{put(&mut b,p,reg,a);continue;}
                    get(&mut b,p,reg)
                }else{
                    let w=b.ins().iconst(types::I32,4);
                    if load{
                        let call=b.ins().call_indirect(rd,read_ptr,&[p,a,w]);
                        let raw=b.inst_results(call)[0];
                        check_fault(&mut b,p,fault_exit);
                        put(&mut b,p,reg,raw);
                        let next=b.ins().iadd_imm(a,4);
                        put(&mut b,p,n,next);
                    }else{
                        let addr=b.ins().iadd_imm(a,-4);
                        let val=get(&mut b,p,reg);
                        b.ins().call_indirect(wr,write_ptr,&[p,addr,w,val]);
                        check_fault(&mut b,p,fault_exit);
                        put(&mut b,p,n,addr);
                    }
                    continue;
                }
            }
            StcGbr=>get(&mut b,p,GBR),
            LdcGbr=>{put(&mut b,p,GBR,a);continue;}
            AddrMem(width,load,mode)=>{
                let (addr,reg)=match mode{
                    AddressMode::IndexedR0=>{
                        let r0=get(&mut b,p,0);
                        (b.ins().iadd(if load{x}else{a},r0),if load{n}else{m})
                    }
                    AddressMode::Disp4Long=>{
                        let d=(word&15)as i64*width as i64;
                        (b.ins().iadd_imm(if load{x}else{a},d),if load{n}else{m})
                    }
                    AddressMode::Disp4R0=>{
                        let d=(word&15)as i64*width as i64;
                        (b.ins().iadd_imm(x,d),0)
                    }
                    AddressMode::Gbr=>{
                        let gbr=get(&mut b,p,GBR);
                        (b.ins().iadd_imm(gbr,word as u8 as i64*width as i64),0)
                    }
                };
                let w=b.ins().iconst(types::I32,width as i64);
                if load{
                    let call=b.ins().call_indirect(rd,read_ptr,&[p,addr,w]);
                    let raw=b.inst_results(call)[0];
                    check_fault(&mut b,p,fault_exit);
                    let val=match width{
                        1=>{let v=b.ins().ireduce(types::I8,raw);b.ins().sextend(types::I32,v)}
                        2=>{let v=b.ins().ireduce(types::I16,raw);b.ins().sextend(types::I32,v)}
                        _=>raw
                    };
                    put(&mut b,p,reg,val);
                }else{
                    let val=get(&mut b,p,reg);
                    b.ins().call_indirect(wr,write_ptr,&[p,addr,w,val]);
                    check_fault(&mut b,p,fault_exit);
                }
                continue;
            }
            MovI => b.ins().iconst(types::I32, imm),
            AddI => b.ins().iadd_imm(a,imm),
            Mov => x, Add => b.ins().iadd(a,x), Sub => b.ins().isub(a,x),
            And => b.ins().band(a,x), Or => b.ins().bor(a,x), Xor => b.ins().bxor(a,x),
            Not => b.ins().bnot(x), Neg => b.ins().ineg(x),
            MovT => get(&mut b,p,T),
            StsPr => get(&mut b,p,PR),
            LdsPr => { let v=get(&mut b,p,n); put(&mut b,p,PR,v); continue; },
            Load(width,inc)=>{
                let w=b.ins().iconst(types::I32,width as i64);
                let call=b.ins().call_indirect(rd,read_ptr,&[p,x,w]);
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
                b.ins().call_indirect(wr,write_ptr,&[p,addr,w,value]);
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
    let final_pc=exit_pc.unwrap_or_else(||b.ins().iadd_imm(start_pc,(words.len()*2) as i64));
    put(&mut b,p,PC,final_pc);
    // Commit a control request only after the complete block and delay slot.
    // The host processes it after all native and Rust frames have returned.
    if let Some((action,arg))=exit_action{
        let a=b.ins().iconst(types::I32,action as i64);
        let v=b.ins().iconst(types::I32,arg as i64);
        b.ins().store(MemFlags::new(),a,p,std::mem::offset_of!(Machine,action)as i32);
        b.ins().store(MemFlags::new(),v,p,std::mem::offset_of!(Machine,argument)as i32);
    }
    b.ins().return_(&[]);
    b.switch_to_block(fault_exit);b.seal_block(fault_exit);b.ins().return_(&[]);
    b.finalize();
    Ok(())
}
fn compile(module:&mut JITModule, words:&[u16], index:usize)->Result<FuncId,Box<dyn std::error::Error>>{
    let mut ctx=module.make_context();
    lower(&mut ctx,words,module.target_config().pointer_type())?;
    let id=module.declare_function(&format!("sh4_block_{index}"),Linkage::Local,&ctx.func.signature)?;
    module.define_function(id,&mut ctx)?;
    Ok(id)
}

struct Case {words:Vec<u16>,input:State,expected:State,cycles_in:u64,cycles_out:u64,ram_in:Ram,ram_out:Ram}
fn parse_ram(s:&str)->Result<Ram,Box<dyn std::error::Error>>{
    if s.len()!=RAM_SIZE*2 || !s.is_ascii(){return Err("invalid RAM encoding".into());}
    let mut ram=[0;RAM_SIZE];
    for(i,b)in ram.iter_mut().enumerate(){*b=u8::from_str_radix(&s[i*2..i*2+2],16)?;}
    Ok(ram)
}
fn parse(path: &str) -> Result<Vec<Case>,Box<dyn std::error::Error>> {
    let source=std::fs::read_to_string(path)?;
    if source.len()>160*1024*1024 { return Err("oracle file too large".into()); }
    let mut cases=Vec::new();
    for line in source.lines() {
        let mut it=line.split_whitespace();
        let n:usize=it.next().ok_or("missing length")?.parse()?;
        if !(1..=64).contains(&n) { return Err("invalid word count".into()); }
        let mut words=Vec::with_capacity(n);
        for _ in 0..n { words.push(u16::from_str_radix(it.next().ok_or("missing word")?,16)?); }
        let mut input=[0;STATE_WORDS];
        let mut expected=[0;STATE_WORDS];
        for v in input.iter_mut().chain(expected.iter_mut()) {
            *v=u32::from_str_radix(it.next().ok_or("missing state")?,16)?;
        }
        let cycles_in=u64::from_str_radix(it.next().ok_or("missing input cycles")?,16)?;
        let cycles_out=u64::from_str_radix(it.next().ok_or("missing output cycles")?,16)?;
        let ram_in=parse_ram(it.next().ok_or("missing input RAM")?)?;
        let ram_out=parse_ram(it.next().ok_or("missing output RAM")?)?;
        if it.next().is_some() || input[16]>1 || expected[16]>1 { return Err("invalid oracle row".into()); }
        cases.push(Case{words,input,expected,cycles_in,cycles_out,ram_in,ram_out});
    }
    if cases.is_empty() || cases.len()>130_000 { return Err("invalid oracle count".into()); }
    Ok(cases)
}
fn run(cases: &[Case]) -> Result<(),Box<dyn std::error::Error>> {
    let start=Instant::now();
    let mut module=JITModule::new(JITBuilder::new(default_libcall_names())?);
    let mut ids=BTreeMap::new();
    for case in cases {
        if !ids.contains_key(&case.words) {
            let id=compile(&mut module,&case.words,ids.len())?;
            ids.insert(case.words.clone(),id);
        }
    }
    let rf=compile(&mut module,&[0x6122,0xe301],ids.len())?;
    let wf=compile(&mut module,&[0x2122,0xe301],ids.len()+1)?;
    let fp_guard=compile(&mut module,&[0xf120,0xe301],ids.len()+2)?;
    let sq_guard=compile(&mut module,&[0x0183,0xe301],ids.len()+3)?;
    module.finalize_definitions()?;
    println!("Compiled {} unique blocks in {:.3} ms", ids.len(),start.elapsed().as_secs_f64()*1000.);
    let start=Instant::now();
    let host_before=host_fp::controls();
    for (i,c) in cases.iter().enumerate() {
        let mut state=Machine{regs:c.input,ram:c.ram_in,fault:0,cycles:c.cycles_in,action:0,argument:0};
        let f:Native=unsafe { std::mem::transmute(module.get_finalized_function(ids[&c.words])) };
        unsafe{invoke_native(f,&mut state,ram_read,ram_write,ram_service);}
        if host_fp::controls()!=host_before{return Err("host floating-point controls leaked".into());}
        if state.regs!=c.expected || state.ram!=c.ram_out || state.cycles!=c.cycles_out || state.fault!=0||state.action!=0{
            return Err(format!("case {i} words {:04x?}: got {:08x?}, expected {:08x?}, RAM match={}, cycles={}/{}, fault={}",c.words,state.regs,c.expected,state.ram==c.ram_out,state.cycles,c.cycles_out,state.fault).into());
        }
    }
    println!("PASS: {} register/T/PC/PR/cycles/RAM comparisons in {:.3} ms",cases.len(),start.elapsed().as_secs_f64()*1000.);
    for(id,reg)in[(rf,2),(wf,1)]{
        let f:Native=unsafe{std::mem::transmute(module.get_finalized_function(id))};
        for addr in [0,RAM_BASE-1,RAM_BASE+61,RAM_BASE+64,u32::MAX]{
            let mut s=Machine{regs:[0;STATE_WORDS],ram:[0xa5;RAM_SIZE],fault:0,cycles:0,action:0,argument:0};
            s.regs[reg]=addr;
            let before=s.regs;
            unsafe{invoke_native(f,&mut s,ram_read,ram_write,ram_service);}
            if s.fault!=1 || s.regs!=before || s.ram!=[0xa5;RAM_SIZE] || s.cycles!=1{
                return Err("invalid guest memory access did not stop block safely".into());
            }
        }
    }
    println!("PASS: 10 out-of-range RAM accesses stopped without writeback or subsequent instruction");
    let f:Native=unsafe{std::mem::transmute(module.get_finalized_function(fp_guard))};
    for mode in [1<<2,1<<3,1<<4,1<<5,1<<6,1<<7,1<<22,1<<19]{
        let mut s=Machine{regs:[0;STATE_WORDS],ram:[0;RAM_SIZE],fault:0,cycles:0,action:0,argument:0};
        s.regs[fpu::FPSCR]=mode;s.regs[fpu::FR+1]=1.0f32.to_bits();s.regs[fpu::FR+2]=2.0f32.to_bits();
        let before=s.regs;
        unsafe{invoke_native(f,&mut s,ram_read,ram_write,ram_service);}
        if s.fault!=2||s.regs!=before||s.cycles!=1{return Err("unsupported FPU mode did not stop safely".into());}
    }
    println!("PASS: 8 unsupported FPSCR modes or odd-register double operations stopped safely");
    let f:Native=unsafe{std::mem::transmute(module.get_finalized_function(sq_guard))};
    for addr in [0xe0000000u32,0xe0000020,0xe3ffffe0,0xe3ffffff]{
        let mut s=Machine{regs:[0;STATE_WORDS],ram:[0xa5;RAM_SIZE],fault:0,cycles:0,action:0,argument:0};
        s.regs[1]=addr;
        let before=s.regs;
        unsafe{invoke_native(f,&mut s,ram_read,ram_write,ram_service);}
        if s.fault!=3||s.regs!=before||s.ram!=[0xa5;RAM_SIZE]||s.cycles!=1{
            return Err("unimplemented store-queue PREF did not stop safely".into());
        }
    }
    println!("PASS: 4 store-queue PREF addresses stopped before subsequent instruction");
    if compile(&mut module,&[0xffff],ids.len()+4).is_ok() { return Err("unsupported opcode accepted".into()); }
    println!("PASS: unsupported opcode rejected");
    for words in [&[0xa000][..],&[0xa000,0x8900][..],&[0x8900,0x0009][..],&[0xa000,0x0009,0x0009][..],&[0x002b][..],&[0xc312,0x0009][..],&[0xa000,0x001b][..]]{
        if compile(&mut module,words,ids.len()+5).is_ok(){
            return Err("malformed branch block accepted".into());
        }
    }
    println!("PASS: 7 malformed branch/slot/control blocks rejected");
    Ok(())
}
fn self_test() -> Vec<Case> {
    let mut input=[0;STATE_WORDS]; input[1]=0x7fff_ffff; input[2]=1; input[PC]=0x8c010000;
    let mut expected=input;
    expected[1]=0x8000_0000; expected[3]=0xffff_ff80; expected[16]=1; expected[4]=1;
    vec![Case{words:vec![0x312c,0xe380,0x4310,0x7301,0x73ff,0x3317,0x0018,0x0429,0x0009],input,expected:{
        // e380: -128; dt: -129; +1 then -1 => -129; SETT overrides comparison.
        expected[3]=0xffff_ff7f; expected[PC]=input[PC]+18; expected
    },cycles_in:0xffff_fffc,cycles_out:0x1_0000_0005,ram_in:[0;RAM_SIZE],ram_out:[0;RAM_SIZE]}]
}
// Compare the actual Rust decoder against every word from the actual C++ decoder.
fn coverage(path:&str)->Result<(),Box<dyn std::error::Error>>{
    let source=std::fs::read_to_string(path)?;
    if source.len()>2*1024*1024{return Err("coverage input too large".into());}
    let mut forms:BTreeMap<u32,(usize,usize)>=BTreeMap::new();
    let mut valid=0usize;let mut accepted=0usize;let mut invalid=0usize;let mut sh4a=0usize;
    let mut rows=0usize;
    for (i,line) in source.lines().enumerate(){
        let mut fields=line.split_whitespace();
        let w=u16::from_str_radix(fields.next().ok_or("missing coverage word")?,16)?;
        let op:u32=fields.next().ok_or("missing coverage op")?.parse()?;
        let only_a:u32=fields.next().ok_or("missing coverage mode")?.parse()?;
        if i!=w as usize||only_a>1||fields.next().is_some(){return Err("invalid coverage row".into());}
        let ok=branch(w).is_some()||decode(w).is_ok();
        if op==0||only_a==1{
            if only_a==1{sh4a+=1;}
            if ok{invalid+=1;}
        }else{
            valid+=1;
            let item=forms.entry(op).or_default();item.0+=1;
            if ok{accepted+=1;item.1+=1;}
        }
        rows+=1;
    }
    if rows!=65536||invalid!=0{return Err(format!("coverage rejected: rows={rows}, invalid accepted={invalid}").into());}
    let complete=forms.values().filter(|(total,yes)|total==yes).count();
    let partial=forms.values().filter(|(total,yes)|*yes>0&&yes<total).count();
    println!("COVERAGE: {complete}/{} forms, {partial} partial, {accepted}/{valid} valid SH-4 encodings, {sh4a} SH-4A-only encodings excluded",forms.len());
    println!("PASS: all 65536 words classified, no invalid/SH-4A-only encoding accepted");
    if (complete,partial,accepted,valid,forms.len())!=(208,0,59000,59001,209){
        return Err("unexpected prototype 25 coverage; review decoder changes".into());
    }
    Ok(())
}
fn main() -> Result<(),Box<dyn std::error::Error>> {
    let args:Vec<String>=std::env::args().collect();
    if args.get(1).map(String::as_str)==Some("--coverage") && args.len()==3{
        return coverage(&args[2]);
    }
    if args.get(1).map(String::as_str)==Some("--aot-validate") && args.len()==4{
        return aot::validate(&args[2],&args[3]);
    }
    if args.get(1).map(String::as_str)==Some("--aot-reload") && args.len()==5{
        return aot::reload(&args[2],&args[3],&args[4]);
    }
    let arg=args.get(1).cloned();
    if arg.as_deref()==Some("--help") {
        println!("ray2dream-cranelift-probe [--self-test | ORACLE.txt]"); return Ok(());
    }
    match arg.as_deref() { None|Some("--self-test")=>{discovery::self_test()?;aot::test_direct_bridge()?;session_cache::self_test()?;run(&self_test())}, Some(path)=>run(&parse(path)?) }
}
