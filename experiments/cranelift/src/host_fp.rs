// SPDX-License-Identifier: GPL-2.0-only
// x86-64 control state for generated SSE/AVX arithmetic. The guard restores
// the caller's MXCSR and x87 control word, not a full x87 register/status save.
use std::arch::asm;
#[cfg(not(target_arch="x86_64"))]
compile_error!("the experimental native backend currently requires x86-64");
#[derive(Clone,Copy,Debug,PartialEq,Eq)]
pub(super) struct Controls{mxcsr:u32,cw:u16}
pub(super) fn controls()->Controls{
    let mut mxcsr=0u32;let mut cw=0u16;
    unsafe{asm!("stmxcsr [{mx}]","fnstcw [{cw}]",mx=in(reg)&mut mxcsr,cw=in(reg)&mut cw,options(nostack,preserves_flags));}
    Controls{mxcsr,cw}
}
fn write(c:Controls){
    unsafe{asm!("ldmxcsr [{mx}]","fldcw [{cw}]",mx=in(reg)&c.mxcsr,cw=in(reg)&c.cw,options(nostack,preserves_flags));}
}
pub(super) fn apply(fpscr:u32){
    let mut c=controls();
    // SH-4 RM=0 is nearest; RM=1 and reserved 2/3 use toward zero.
    let rc=if fpscr&3==0{0}else{3};
    c.mxcsr=(c.mxcsr&!(0x6000|0x8040|0x3f))|0x1f80|(rc<<13);
    if fpscr&(1<<18)!=0{c.mxcsr|=0x8040;}
    c.cw=(c.cw&!0x0c00)|0x003f|((rc as u16)<<10);
    write(c);
}
pub(super) struct Guard(Controls);
impl Guard{
    pub(super) fn enter(fpscr:u32)->Self{let saved=controls();apply(fpscr);Self(saved)}
}
impl Drop for Guard{fn drop(&mut self){write(self.0);}}
