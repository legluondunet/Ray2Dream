// SPDX-License-Identifier: GPL-2.0-only
// Test-only dispatch of precompiled synthetic basic blocks. No game-specific code.
use super::*;
use memmap2::Mmap;
use std::collections::BTreeSet;
const BASE:u32=0x8c010000;
const LIMIT:usize=2048;
type Blocks=BTreeMap<u32,Vec<u16>>;
pub(super) struct Program {case:Case,blocks:Blocks}
fn patch(words:&mut [u16],index:usize,expected:u16,replacement:u16)->Result<(),String>{
    let w=words.get_mut(index).ok_or("patch address outside image")?;
    if *w!=expected{return Err("original instruction signature mismatch".into());}
    // For this prototype only allow non-control instructions of equal length.
    if branch(expected).is_some()||branch(replacement).is_some()||
        decode(expected).is_err()||decode(replacement).is_err(){
        return Err("unsupported patch instruction".into());
    }
    *w=replacement;
    Ok(())
}
fn split(words:&[u16],base:u32)->Result<Blocks,String>{
    if words.is_empty()||words.len()>64||base&1!=0{return Err("invalid synthetic image".into());}
    let end=base.checked_add((words.len()*2)as u32).ok_or("address overflow")?;
    let mut cuts=BTreeSet::from([0,words.len()]);
    let mut slots=BTreeSet::new();
    let mut i=0;
    while i<words.len(){
        let w=words[i];
        if let Some(op)=branch(w){
            let span=if op.delayed(){2}else{1};
            if i+span>words.len(){return Err("missing delay slot".into());}
            if span==2{
                if branch(words[i+1]).is_some(){return Err("branch in delay slot".into());}
                decode(words[i+1])?;
                slots.insert(i+1);
            }
            cuts.insert(i+span);
            let disp=match op{
                Branch::Cond{..}=>Some((w as u8 as i8 as i32)*2),
                Branch::Relative{..}=>Some((((w<<4)as i16>>4)as i32)*2),
                _=>None,
            };
            if let Some(d)=disp{
                let target=(base as i64)+(i as i64)*2+4+d as i64;
                if target>=base as i64&&target<end as i64{
                    cuts.insert(((target-base as i64)/2)as usize);
                }
            }
            i+=span;
        }else{decode(w)?;i+=1;}
    }
    if cuts.iter().any(|i|slots.contains(i)){return Err("target enters delay slot".into());}
    let boundaries:Vec<_>=cuts.into_iter().collect();
    let mut blocks=Blocks::new();
    for pair in boundaries.windows(2){
        blocks.insert(base+(pair[0]*2)as u32,words[pair[0]..pair[1]].to_vec());
    }
    Ok(blocks)
}
pub(super) fn prepare(path:&str)->Result<Vec<Program>,Box<dyn std::error::Error>>{
    let cases=parse(path)?;
    if cases.len()!=4*128{return Err("unexpected program oracle count".into());}
    let mut out=Vec::new();
    for (i,c) in cases.into_iter().enumerate(){
        if c.input[PC]!=BASE{return Err("unexpected program base".into());}
        let mut words=c.words.clone();
        if i/128==3{
            // The oracle supplies original words but evaluates the patched program.
            // Only the synthetic MOV #3,R0 is replaced by MOV #7,R0.
            patch(&mut words,0,0xe003,0xe007)?;
        }
        let blocks=split(&words,BASE)?;
        out.push(Program{case:c,blocks});
    }
    Ok(out)
}
pub(super) fn extend_keys(programs:&[Program],wanted:&mut BTreeSet<Vec<u16>>){
    for p in programs{wanted.extend(p.blocks.values().cloned());}
}
fn execute(m:&mut Machine,blocks:&Blocks,mapped:&BTreeMap<Vec<u16>,Mmap>,end:u32,limit:usize)->Result<usize,String>{
    for n in 0..=limit{
        if m.fault!=0{return Err("guest memory fault".into());}
        if m.action!=0{return Err("runtime control action unavailable in synthetic dispatcher".into());}
        if m.regs[PC]==end{return Ok(n);}
        if n==limit{return Err("block budget exhausted".into());}
        let words=blocks.get(&m.regs[PC]).ok_or("unmapped guest PC")?;
        let code=mapped.get(words).ok_or("missing AOT block")?;
        let f:Native=unsafe{std::mem::transmute(code.as_ptr())};
        unsafe{invoke_native(f,m,ram_read,ram_write,ram_service);}
    }
    unreachable!()
}
pub(super) fn validate(programs:&[Program],mapped:&BTreeMap<Vec<u16>,Mmap>)->Result<(),Box<dyn std::error::Error>>{
    let mut total=0;
    for (i,p) in programs.iter().enumerate(){
        let c=&p.case;
        let mut m=Machine{regs:c.input,ram:c.ram_in,fault:0,cycles:c.cycles_in,action:0,argument:0};
        let end=BASE+(c.words.len()*2)as u32;
        total+=execute(&mut m,&p.blocks,mapped,end,LIMIT)?;
        if m.regs!=c.expected||m.ram!=c.ram_out||m.cycles!=c.cycles_out||m.fault!=0{
            return Err(format!("program {i} mismatch: regs {:08x?} expected {:08x?}; cycles {}/{}",m.regs,c.expected,m.cycles,c.cycles_out).into());
        }
    }
    println!("PASS: {} complete AOT program comparisons, {} native block executions, no recompilation",programs.len(),total);
    let p=&programs[0];
    let mut m=Machine{regs:p.case.input,ram:p.case.ram_in,fault:0,cycles:0,action:0,argument:0};
    m.regs[PC]=BASE+1;
    if execute(&mut m,&p.blocks,mapped,BASE+64,LIMIT).unwrap_err()!="unmapped guest PC"{
        return Err("bad PC not rejected".into());
    }
    m.regs[PC]=BASE;
    if execute(&mut m,&p.blocks,mapped,BASE+64,0).unwrap_err()!="block budget exhausted"{
        return Err("budget not enforced".into());
    }
    let mut words=[0xe003,0x0009];
    if patch(&mut words,0,0xe004,0xe007).is_ok()||words!=[0xe003,0x0009]||
       patch(&mut words,2,0xe003,0xe007).is_ok()||
       patch(&mut words,0,0xe003,0xa000).is_ok(){
        return Err("invalid patch accepted".into());
    }
    if split(&[0x8900,0xa000,0x0009,0x0009],BASE).is_ok()||
       split(&[0xa000],BASE).is_ok(){
        return Err("malformed program accepted".into());
    }
    println!("PASS: 7 dispatch, patch-signature and block-discovery rejection checks");
    Ok(())
}
