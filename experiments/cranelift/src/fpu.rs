// SPDX-License-Identifier: GPL-2.0-only
// FPU subset: PR/SZ/FR plus RM/DN host controls; exception flags remain unsupported.
// Not a complete SH-4 exception/rounding/bank implementation.
use super::{get,put,Machine,T};
use cranelift_frontend::FunctionBuilder;
use cranelift_codegen::ir::{types,Block,InstBuilder,MemFlags,Value,condcodes::{FloatCC,IntCC}};
pub(super) const FR:usize=19;
const FPUL:usize=35;
pub(super) const FPSCR:usize=36;
const XF:usize=37;
const PR_MODE:i64=1<<19;
pub(super) const SZ_MODE:i64=1<<20;
pub(super) const FR_MODE:i64=1<<21;
const MODE_MASK:i64=PR_MODE|SZ_MODE|FR_MODE|3|(1<<18);
#[derive(Clone,Copy,Debug)]
pub(super) enum Op{Add,Sub,Mul,Div,Eq,Gt,Mov,Neg,Abs,Sqrt,Zero,One,Sts,Lds,Float,Trc,Ipr,Trv,CnvSd,CnvDs,Rsqrt}
pub(super) fn decode(w:u16)->Result<Op,String>{
    use self::Op::*;
    if w&0xf3ff==0xf1fd{return Ok(Trv);}
    if w&0xf1ff==0xf0ad{return Ok(CnvSd);}
    if w&0xf1ff==0xf0bd{return Ok(CnvDs);}
    Ok(match w&0xf00f{
        0xf000=>Add,0xf001=>Sub,0xf002=>Mul,0xf003=>Div,
        0xf004=>Eq,0xf005=>Gt,0xf00c=>Mov,
        _=>match w&0xf0ff{
            0xf04d=>Neg,0xf05d=>Abs,0xf06d=>Sqrt,0xf07d=>Rsqrt,
            0xf08d=>Zero,0xf09d=>One,0xf00d=>Sts,0xf01d=>Lds,
            0xf02d=>Float,0xf03d=>Trc,0xf0ed=>Ipr,
            _=>return Err(format!("unsupported FPU word {w:04x}")),
        }
    })
}
fn read_double(b:&mut FunctionBuilder,p:Value,index:usize)->Value{
    let bits=get(b,p,index);
    let single=b.ins().bitcast(types::F32,MemFlags::new(),bits);
    b.ins().fpromote(types::F64,single)
}
fn write_double(b:&mut FunctionBuilder,p:Value,index:usize,v:Value){
    let single=b.ins().fdemote(types::F32,v);
    let bits=b.ins().bitcast(types::I32,MemFlags::new(),single);
    put(b,p,index,bits);
}
fn dot4(b:&mut FunctionBuilder,a:[Value;4],x:[Value;4])->Value{
    let mut acc=b.ins().fmul(a[0],x[0]);
    for i in 1..4{
        let product=b.ins().fmul(a[i],x[i]);
        acc=b.ins().fadd(acc,product);
    }
    acc
}
// SH-4 doubles use the even FR as the high 32-bit word.
fn get_dr(b:&mut FunctionBuilder,p:Value,n:usize)->Value{
    let hi=get(b,p,FR+n);
    let lo=get(b,p,FR+n+1);
    let hi=b.ins().uextend(types::I64,hi);
    let hi=b.ins().ishl_imm(hi,32);
    let lo=b.ins().uextend(types::I64,lo);
    let bits=b.ins().bor(hi,lo);
    b.ins().bitcast(types::F64,MemFlags::new(),bits)
}
fn set_dr(b:&mut FunctionBuilder,p:Value,n:usize,v:Value){
    let bits=b.ins().bitcast(types::I64,MemFlags::new(),v);
    let hi=b.ins().ushr_imm(bits,32);
    let hi=b.ins().ireduce(types::I32,hi);
    let lo=b.ins().ireduce(types::I32,bits);
    put(b,p,FR+n,hi);put(b,p,FR+n+1,lo);
}
fn truncate(b:&mut FunctionBuilder,p:Value,v:Value){
    let converted=b.ins().fcvt_to_sint_sat(types::I32,v);
    let nan=b.ins().fcmp(FloatCC::Unordered,v,v);
    let min=b.ins().iconst(types::I32,i32::MIN as i64);
    let result=b.ins().select(nan,min,converted);
    put(b,p,FPUL,result);
}
fn emit_double(b:&mut FunctionBuilder,p:Value,n:usize,m:usize,op:Op){
    use self::Op::*;
    let a=get_dr(b,p,n);
    let result=match op{
        CnvSd=>{
            let src=get(b,p,FPUL);
            let f=b.ins().bitcast(types::F32,MemFlags::new(),src);
            b.ins().fpromote(types::F64,f)
        }
        CnvDs=>{
            let f=b.ins().fdemote(types::F32,a);
            let bits=b.ins().bitcast(types::I32,MemFlags::new(),f);
            put(b,p,FPUL,bits);return;
        }
        Float=>{
            let src=get(b,p,FPUL);
            b.ins().fcvt_from_sint(types::F64,src)
        }
        Trc=>{truncate(b,p,a);return;}
        Sqrt=>b.ins().sqrt(a),
        Add|Sub|Mul|Div|Eq|Gt=>{
            let x=get_dr(b,p,m);
            match op{
                Add=>b.ins().fadd(a,x),
                Sub=>b.ins().fsub(a,x),
                Mul=>b.ins().fmul(a,x),
                Div=>b.ins().fdiv(a,x),
                _=>{
                    let cmp=b.ins().fcmp(if matches!(op,Eq){FloatCC::Equal}else{FloatCC::GreaterThan},a,x);
                    let t=b.ins().uextend(types::I32,cmp);
                    put(b,p,T,t);return;
                }
            }
        }
        _=>unreachable!(),
    };
    set_dr(b,p,n,result);
}
// Reject unsupported rounding, denormal and exception bits before changing state.
pub(super) fn guard_mode(b:&mut FunctionBuilder,p:Value,mode:Value,exit:Block){
    let unknown=b.ins().band_imm(mode,!MODE_MASK);
    let valid=b.create_block();let invalid=b.create_block();
    let ok=b.ins().icmp_imm(IntCC::Equal,unknown,0);
    b.ins().brif(ok,valid,&[],invalid,&[]);
    b.switch_to_block(invalid);b.seal_block(invalid);
    let fault=b.ins().iconst(types::I32,2);
    b.ins().store(MemFlags::new(),fault,p,std::mem::offset_of!(Machine,fault) as i32);
    b.ins().jump(exit,&[]);
    b.switch_to_block(valid);b.seal_block(valid);
}
pub(super) fn set_mode(b:&mut FunctionBuilder,p:Value,value:Value,exit:Block){
    let value=b.ins().band_imm(value,0x003fffff);
    guard_mode(b,p,value,exit);
    let old=get(b,p,FPSCR);
    let changed=b.ins().bxor(old,value);
    let changed=b.ins().band_imm(changed,FR_MODE);
    let swap=b.ins().icmp_imm(IntCC::NotEqual,changed,0);
    let swap_block=b.create_block();let done=b.create_block();
    b.ins().brif(swap,swap_block,&[],done,&[]);
    b.switch_to_block(swap_block);b.seal_block(swap_block);
    for i in 0..16{
        let front=get(b,p,FR+i);let back=get(b,p,XF+i);
        put(b,p,FR+i,back);put(b,p,XF+i,front);
    }
    b.ins().jump(done,&[]);
    b.switch_to_block(done);b.seal_block(done);
    put(b,p,FPSCR,value);
}
pub(super) fn pair_index(field:usize)->usize{
    (if field&1!=0{XF}else{FR})+(field&14)
}
fn move_reg(b:&mut FunctionBuilder,p:Value,n:usize,m:usize,mode:Value){
    let sz=b.ins().band_imm(mode,SZ_MODE);
    let pair=b.ins().icmp_imm(IntCC::NotEqual,sz,0);
    let wide=b.create_block();let single=b.create_block();let done=b.create_block();
    b.ins().brif(pair,wide,&[],single,&[]);
    b.switch_to_block(wide);b.seal_block(wide);
    let src=pair_index(m);let dst=pair_index(n);
    let hi=get(b,p,src);let lo=get(b,p,src+1);
    put(b,p,dst,hi);put(b,p,dst+1,lo);
    b.ins().jump(done,&[]);
    b.switch_to_block(single);b.seal_block(single);
    let value=get(b,p,FR+m);put(b,p,FR+n,value);
    b.ins().jump(done,&[]);
    b.switch_to_block(done);b.seal_block(done);
}
pub(super) fn emit(b:&mut FunctionBuilder,p:Value,n:usize,m:usize,op:Op,exit:Block){
    use self::Op::*;
    let fpscr=get(b,p,FPSCR);
    guard_mode(b,p,fpscr,exit);
    if matches!(op,Mov){move_reg(b,p,n,m,fpscr);return;}
    let precision=b.ins().band_imm(fpscr,PR_MODE);
    let binary=matches!(op,Add|Sub|Mul|Div|Eq|Gt);
    let double_only=matches!(op,CnvSd|CnvDs);
    let double_ok=n%2==0&&(!binary||m%2==0)&&(binary||matches!(op,Sqrt|Float|Trc|CnvSd|CnvDs));
    let single_ok=!double_only;
    let single=b.create_block();
    let double=b.create_block();
    let invalid=b.create_block();
    let done=b.create_block();
    let is_single=b.ins().icmp_imm(IntCC::Equal,precision,0);
    let other=b.create_block();
    b.ins().brif(is_single,if single_ok{single}else{invalid},&[],other,&[]);
    b.switch_to_block(other);b.seal_block(other);
    let is_double=b.ins().icmp_imm(IntCC::Equal,precision,PR_MODE);
    b.ins().brif(is_double,if double_ok{double}else{invalid},&[],invalid,&[]);
    b.switch_to_block(invalid);b.seal_block(invalid);
    let fault=b.ins().iconst(types::I32,2);
    b.ins().store(MemFlags::new(),fault,p,std::mem::offset_of!(Machine,fault) as i32);
    b.ins().jump(exit,&[]);
    b.switch_to_block(single);b.seal_block(single);
    if single_ok{emit_single(b,p,n,m,op);}
    b.ins().jump(done,&[]);
    b.switch_to_block(double);b.seal_block(double);
    if double_ok{emit_double(b,p,n,m,op);}
    b.ins().jump(done,&[]);
    b.switch_to_block(done);b.seal_block(done);
}
fn emit_single(b:&mut FunctionBuilder,p:Value,n:usize,m:usize,op:Op){
    use self::Op::*;
    let a=get(b,p,FR+n);let x=get(b,p,FR+m);
    let v=match op{
        Mov=>x,
        Neg=>b.ins().bxor_imm(a,0x80000000u32 as i32 as i64),
        Abs=>b.ins().band_imm(a,0x7fffffff),
        Zero=>b.ins().iconst(types::I32,0),
        One=>b.ins().iconst(types::I32,0x3f800000),
        Sts=>get(b,p,FPUL),
        Lds=>{put(b,p,FPUL,a);return;}
        Float=>{
            let src=get(b,p,FPUL);
            let result=b.ins().fcvt_from_sint(types::F32,src);
            b.ins().bitcast(types::I32,MemFlags::new(),result)
        }
        Trc=>{
            let af=b.ins().bitcast(types::F32,MemFlags::new(),a);
            truncate(b,p,af);return;
        }
        Ipr=>{
            // FIPR packs both vector indices into the raw n nibble.
            let dst=n&12;
            let src=(n&3)*4;
            let lhs=std::array::from_fn(|i|read_double(b,p,FR+dst+i));
            let rhs=std::array::from_fn(|i|read_double(b,p,FR+src+i));
            let result=dot4(b,lhs,rhs);
            write_double(b,p,FR+dst+3,result);return;
        }
        Trv=>{
            let dst=n&12;
            // Snapshot input vector before writing any output. XF is column-major.
            let input=std::array::from_fn(|i|read_double(b,p,FR+dst+i));
            let result:[Value;4]=std::array::from_fn(|row|{
                let matrix=std::array::from_fn(|col|read_double(b,p,XF+row+4*col));
                dot4(b,matrix,input)
            });
            for(i,v)in result.into_iter().enumerate(){write_double(b,p,FR+dst+i,v);}
            return;
        }
        _=>{
            let af=b.ins().bitcast(types::F32,MemFlags::new(),a);
            let xf=b.ins().bitcast(types::F32,MemFlags::new(),x);
            let f=match op{
                Add=>b.ins().fadd(af,xf),Sub=>b.ins().fsub(af,xf),
                Mul=>b.ins().fmul(af,xf),Div=>b.ins().fdiv(af,xf),
                Sqrt=>b.ins().sqrt(af),
                Rsqrt=>{
                    let root=b.ins().sqrt(af);
                    let one=b.ins().f32const(1.0);
                    b.ins().fdiv(one,root)
                }
                Eq|Gt=>{
                    let cmp=b.ins().fcmp(if matches!(op,Eq){FloatCC::Equal}else{FloatCC::GreaterThan},af,xf);
                    let t=b.ins().uextend(types::I32,cmp);
                    put(b,p,T,t);return;
                }
                _=>unreachable!(),
            };
            b.ins().bitcast(types::I32,MemFlags::new(),f)
        }
    };
    put(b,p,FR+n,v);
}
