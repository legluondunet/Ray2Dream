// SPDX-License-Identifier: GPL-2.0-only
// First FPU subset: FPSCR=0, IEEE binary32 on a host using default FP environment.
// Not a complete SH-4 exception/rounding/bank implementation.
use super::{get,put,Machine,T};
use cranelift_frontend::FunctionBuilder;
use cranelift_codegen::ir::{types,Block,InstBuilder,MemFlags,Value,condcodes::{FloatCC,IntCC}};
pub(super) const FR:usize=19;
const FPUL:usize=35;
pub(super) const FPSCR:usize=36;
#[derive(Clone,Copy,Debug)]
pub(super) enum Op{Add,Sub,Mul,Div,Eq,Gt,Mov,Neg,Abs,Sqrt,Zero,One,Sts,Lds}
pub(super) fn decode(w:u16)->Result<Op,String>{
    use self::Op::*;
    Ok(match w&0xf00f{
        0xf000=>Add,0xf001=>Sub,0xf002=>Mul,0xf003=>Div,
        0xf004=>Eq,0xf005=>Gt,0xf00c=>Mov,
        _=>match w&0xf0ff{
            0xf04d=>Neg,0xf05d=>Abs,0xf06d=>Sqrt,
            0xf08d=>Zero,0xf09d=>One,0xf00d=>Sts,0xf01d=>Lds,
            _=>return Err(format!("unsupported FPU word {w:04x}")),
        }
    })
}
pub(super) fn emit(b:&mut FunctionBuilder,p:Value,n:usize,m:usize,op:Op,exit:Block){
    use self::Op::*;
    // Until FPSCR/banked-register support is implemented, reject all other modes.
    let fpscr=get(b,p,FPSCR);
    let ok=b.ins().icmp_imm(IntCC::Equal,fpscr,0);
    let valid=b.create_block();let invalid=b.create_block();
    b.ins().brif(ok,valid,&[],invalid,&[]);
    b.switch_to_block(invalid);b.seal_block(invalid);
    let fault=b.ins().iconst(types::I32,2);
    b.ins().store(MemFlags::new(),fault,p,std::mem::offset_of!(Machine,fault) as i32);
    b.ins().jump(exit,&[]);
    b.switch_to_block(valid);b.seal_block(valid);
    let a=get(b,p,FR+n);let x=get(b,p,FR+m);
    let v=match op{
        Mov=>x,
        Neg=>b.ins().bxor_imm(a,0x80000000u32 as i32 as i64),
        Abs=>b.ins().band_imm(a,0x7fffffff),
        Zero=>b.ins().iconst(types::I32,0),
        One=>b.ins().iconst(types::I32,0x3f800000),
        Sts=>get(b,p,FPUL),
        Lds=>{put(b,p,FPUL,a);return;}
        _=>{
            let af=b.ins().bitcast(types::F32,MemFlags::new(),a);
            let xf=b.ins().bitcast(types::F32,MemFlags::new(),x);
            let f=match op{
                Add=>b.ins().fadd(af,xf),Sub=>b.ins().fsub(af,xf),
                Mul=>b.ins().fmul(af,xf),Div=>b.ins().fdiv(af,xf),
                Sqrt=>b.ins().sqrt(af),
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
