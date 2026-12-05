// SPDX-License-Identifier: GPL-2.0-only
// Bounded static discovery of reachable SH-4 basic blocks in a supplied image.
// No original game data or host-native executable files are read here.
use super::{branch,decode,Branch,Op};
use std::collections::{BTreeMap,BTreeSet};

const MAX_IMAGE_WORDS:usize=8*1024*1024;
const MAX_BLOCK_WORDS:usize=64;

#[derive(Debug,PartialEq,Eq)]
pub(super) struct Plan {
    pub blocks:BTreeMap<u32,Vec<u16>>,
    pub external:BTreeSet<u32>,
    pub indirect:BTreeSet<u32>,
    pub unsupported:BTreeSet<u32>,
    pub runtime_controls:BTreeSet<u32>,
}
#[derive(Clone,Copy)]
struct Node { span:usize, terminal:bool }

pub(super) fn discover(image:&[u16],base:u32,seeds:&[u32],limit:usize)->Result<Plan,String>{
    if image.is_empty()||image.len()>MAX_IMAGE_WORDS||base&1!=0||seeds.is_empty()||limit==0{
        return Err("invalid discovery image, entries or budget".into());
    }
    let end=base.checked_add((image.len()*2) as u32).ok_or("image address overflow")?;
    let inside=|pc:u32|pc>=base&&pc<end&&pc&1==0;
    let word=|pc:u32|image[((pc-base)/2) as usize];
    let mut pending=BTreeSet::new();
    let mut leaders=BTreeSet::new();
    for &seed in seeds{
        if !inside(seed){return Err("entry outside image or unaligned".into());}
        pending.insert(seed);leaders.insert(seed);
    }
    let mut seen=BTreeSet::new();
    let mut slots=BTreeSet::new();
    let mut nodes:BTreeMap<u32,Node>=BTreeMap::new();
    let mut result=Plan{blocks:BTreeMap::new(),external:BTreeSet::new(),indirect:BTreeSet::new(),
        unsupported:BTreeSet::new(),runtime_controls:BTreeSet::new()};
    while let Some(pc)=pending.pop_first(){
        if slots.contains(&pc){return Err("control flow enters a delay slot".into());}
        if seen.contains(&pc){continue;}
        if seen.len()>=limit{return Err("discovery instruction budget exhausted".into());}
        seen.insert(pc);
        let w=word(pc);
        let mut successors=Vec::new();
        let node=if let Some(flow)=branch(w){
            let span=if flow.delayed(){2}else{1};
            if span==2{
                let slot=pc.checked_add(2).ok_or("slot address overflow")?;
                if !inside(slot){return Err("missing delay slot".into());}
                if seen.contains(&slot)||leaders.contains(&slot)||pending.contains(&slot){
                    return Err("control flow enters a delay slot".into());
                }
                let sw=word(slot);
                if branch(sw).is_some(){return Err("branch in delay slot".into());}
                match decode(sw){
                    Ok(Op::PcLoad(_)|Op::Mova)|Err(_)=>{
                        result.unsupported.insert(pc);
                        // Do not follow a branch whose delay slot cannot be compiled.
                        slots.insert(slot);
                        continue;
                    }
                    Ok(_)=>{}
                }
                slots.insert(slot);
            }
            let fall=pc.wrapping_add((2*span) as u32);
            match flow{
                Branch::Cond{..}=>{
                    let disp=(w as u8 as i8 as i32)*2;
                    successors.push(pc.wrapping_add(4).wrapping_add_signed(disp));
                    successors.push(fall);
                }
                Branch::Relative{link}=>{
                    let disp=(((w<<4) as i16)>>4) as i32*2;
                    successors.push(pc.wrapping_add(4).wrapping_add_signed(disp));
                    if link{successors.push(fall);}
                }
                Branch::Register{link,..}=>{
                    result.indirect.insert(pc);
                    if link{successors.push(fall);}
                }
                Branch::Return|Branch::Rte=>{
                    result.indirect.insert(pc);
                }
                Branch::Trap|Branch::Sleep=>{
                    result.runtime_controls.insert(pc);
                    successors.push(fall);
                }
            }
            Node{span,terminal:true}
        }else{
            if decode(w).is_err(){
                result.unsupported.insert(pc);
                continue;
            }
            successors.push(pc+2);
            Node{span:1,terminal:false}
        };
        nodes.insert(pc,node);
        for target in successors{
            if inside(target){
                if slots.contains(&target){return Err("control flow enters a delay slot".into());}
                if node.terminal{leaders.insert(target);}
                if !seen.contains(&target){pending.insert(target);}
            }else{
                result.external.insert(target);
            }
        }
    }
    // A second pass splits at every discovered entry, even when a branch reaches
    // an address in a previously visited linear path. Delay pairs stay atomic.
    let mut current:Vec<u16>=Vec::new();
    let mut start=base;
    let mut next=base;
    for (pc,node) in nodes{
        if !current.is_empty()&&(pc!=next||leaders.contains(&pc)||current.len()+node.span>MAX_BLOCK_WORDS){
            result.blocks.insert(start,std::mem::take(&mut current));
        }
        if current.is_empty(){start=pc;}
        let offset=((pc-base)/2) as usize;
        current.extend_from_slice(&image[offset..offset+node.span]);
        next=pc+(2*node.span) as u32;
        if node.terminal{result.blocks.insert(start,std::mem::take(&mut current));}
    }
    if !current.is_empty(){result.blocks.insert(start,current);}
    Ok(result)
}

// Discover only a prefix starting at the actual guest PC. No speculative graph
// traversal. End at bus operations so guest writes cannot leave later decoded
// instructions in this block stale; branch/delay pairs remain indivisible.
pub(super) fn prefix(words:&[u16])->(usize,bool){
    if words.is_empty()||words.len()>MAX_BLOCK_WORDS{return (0,false);}
    for (i,&w) in words.iter().enumerate(){
        if let Some(flow)=branch(w){
            if !flow.delayed(){return (i+1,false);}
            let Some(&slot)=words.get(i+1) else{return (i,false);};
            if branch(slot).is_some(){return (i,false);}
            match decode(slot){
                Ok(Op::PcLoad(_)|Op::Mova)|Err(_)=>return (i,false),
                Ok(_)=>return (i+2,true),
            }
        }
        let Ok(op)=decode(w) else{return (i,false);};
        if matches!(op,Op::Load(..)|Op::Store(..)|Op::AddrMem(..)|Op::PcLoad(..)|
            Op::ByteLogic(..)|Op::Special(_,_,true)|Op::Mac(..)|Op::FpWrite(true)|
            Op::FpMem(..)|Op::SrWrite(..)|Op::SrPush|Op::Tas|Op::Pref|Op::Movca|Op::CacheHint){
            return (i+1,false);
        }
    }
    (words.len(),false)
}
pub(super) fn self_test()->Result<(),Box<dyn std::error::Error>>{
    const BASE:u32=0x8c010000;
    let image=[0xe103,0xe000,0x7001,0x4110,0x8bfc,0xb002,0x0009,0xa003,0x0009,0x7005,0x000b,0x0009];
    let p=discover(&image,BASE,&[BASE],64)?;
    let layout:Vec<_>=p.blocks.iter().map(|(&pc,w)|(pc-BASE,w.len())).collect();
    if layout!=[(0,2),(4,3),(10,2),(14,2),(18,3)]||
        p.external!=BTreeSet::from([BASE+24])||p.indirect!=BTreeSet::from([BASE+20])||
        !p.unsupported.is_empty()||!p.runtime_controls.is_empty(){
        return Err(format!("discovery call/loop layout mismatch: {p:?}").into());
    }
    for words in p.blocks.values(){super::aot::compile_bridge(words)?;}
    // An indirect jump does not imply the bytes after its delay slot are code.
    let p=discover(&[0x402b,0x0009,0xffff],BASE,&[BASE],8)?;
    if p.blocks.len()!=1||!p.indirect.contains(&BASE)||!p.unsupported.is_empty(){
        return Err("indirect jump incorrectly scans data".into());
    }
    let p=discover(&[0x400b,0x0009,0x000b,0x0009],BASE,&[BASE],8)?;
    if p.blocks.len()!=2||p.indirect!=BTreeSet::from([BASE,BASE+4]){
        return Err("indirect call continuation missing".into());
    }
    let p=discover(&[0xe001,0xffff,0xe002],BASE,&[BASE],8)?;
    if p.blocks.len()!=1||p.unsupported!=BTreeSet::from([BASE+2]){
        return Err("unsupported instruction was not isolated".into());
    }
    let p=discover(&[0xa000,0x9000,0x0009],BASE,&[BASE],8)?;
    if !p.blocks.is_empty()||p.unsupported!=BTreeSet::from([BASE]){
        return Err("unsupported PC-relative slot accepted".into());
    }
    // Later direct targets split earlier linear paths.
    let p=discover(&[0xe001,0x7001,0xaffd,0x0009],BASE,&[BASE],8)?;
    if p.blocks.keys().copied().collect::<Vec<_>>()!=[BASE,BASE+2]{
        return Err("late branch target not split".into());
    }
    let p=discover(&[0x0009;65],BASE,&[BASE],65)?;
    if p.blocks.values().map(Vec::len).collect::<Vec<_>>()!=[64,1]{
        return Err("block length cap not enforced".into());
    }
    for (image,seeds,limit) in [
        (&[0xa000][..],&[BASE][..],8),
        (&[0xa000,0x8900][..],&[BASE][..],8),
        (&[0xafff,0x0009][..],&[BASE][..],8),
        (&[0xa000,0x0009][..],&[BASE,BASE+2][..],8),
        (&[0x0009,0x0009][..],&[BASE][..],1),
        (&[0x0009][..],&[BASE+1][..],8),
    ]{
        if discover(image,BASE,seeds,limit).is_ok(){return Err("invalid discovery accepted".into());}
    }
    for (words,expected) in [
        (&[0xe001,0x2122,0xe002][..],(2,false)),
        (&[0xe001,0xffff][..],(1,false)),
        (&[0xffff][..],(0,false)),
        (&[0x0009,0xa000][..],(1,false)),
        (&[0xa000,0x0009][..],(2,true)),
        (&[0xa000,0x9000][..],(0,false)),
        (&[0x0009;64][..],(64,false)),
        (&[0x8900,0x0009][..],(1,false)),
    ]{
        if prefix(words)!=expected{return Err("lazy prefix classification mismatch".into());}
    }
    println!("PASS: bounded lazy prefixes, memory barriers and atomic delay pairs");
    println!("PASS: static discovery, direct/indirect control flow, late splits, limits, unsupported words and delay-slot guards");
    Ok(())
}
