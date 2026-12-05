// SPDX-License-Identifier: GPL-2.0-only
// Test-only local AOT cache. Never use as a production loader of arbitrary executable files.
use super::*;
use cranelift_codegen::{Context,settings::{self,Configurable},ir::Signature,isa::{OwnedTargetIsa,TargetIsa}};
use sha2::{Digest,Sha256};
use memmap2::{Mmap,MmapMut};
use std::io::{Cursor,Read as IoRead,Write as IoWrite};
use std::collections::BTreeSet;
const MAX_FILE:usize=4*1024*1024;
const MAX_CODE:usize=16384;
const HEADER:&str=concat!("RAY2DREAM-AOT-TEST-16|",env!("CARGO_PKG_VERSION"),"|");
fn tag()->String{format!("{HEADER}{}|{}|cranelift-0.116.1|abi-4ptr-state71-action\n",std::env::consts::OS,std::env::consts::ARCH)}
fn keys(cases:&[Case])->BTreeSet<Vec<u16>>{cases.iter().map(|c|c.words.clone()).collect()}
fn read_u32(c:&mut Cursor<&[u8]>)->Result<u32,Box<dyn std::error::Error>>{
    let mut b=[0;4];c.read_exact(&mut b)?;Ok(u32::from_le_bytes(b))
}
fn hash(data:&[u8])->String{format!("{:x}",Sha256::digest(data))}
fn make_isa()->Result<OwnedTargetIsa,Box<dyn std::error::Error>>{
    if !cfg!(target_arch="x86_64"){return Err("x86-64 only".into());}
    let mut flags=settings::builder();
    flags.set("opt_level","speed")?;
    flags.set("is_pic","true")?;
    Ok(cranelift_native::builder().map_err(|e|e.to_string())?.finish(settings::Flags::new(flags))?)
}
fn compile_bytes(isa:&dyn TargetIsa,words:&[u16])->Result<Vec<u8>,Box<dyn std::error::Error>>{
    let mut ctx=Context::new();
    ctx.func.signature=Signature::new(isa.default_call_conv());
    lower(&mut ctx,words,isa.pointer_type())?;
    let code=ctx.compile(isa,&mut Default::default()).map_err(|e|format!("{e:?}"))?;
    if !code.buffer.relocs().is_empty(){return Err("unexpected relocation in cache block".into());}
    let bytes=code.code_buffer();
    if bytes.is_empty() || bytes.len()>MAX_CODE{return Err("invalid compiled code size".into());}
    Ok(bytes.to_vec())
}
fn generate(unique:&BTreeSet<Vec<u16>>)->Result<Vec<u8>,Box<dyn std::error::Error>>{
    let isa=make_isa()?;
    let mut out=tag().into_bytes();
    out.extend_from_slice(&(unique.len() as u32).to_le_bytes());
    for words in unique{
        let bytes=compile_bytes(isa.as_ref(),words)?;
        out.extend_from_slice(&(words.len() as u32).to_le_bytes());
        for w in words{out.extend_from_slice(&w.to_le_bytes());}
        out.extend_from_slice(&(bytes.len() as u32).to_le_bytes());
        out.extend_from_slice(&bytes);
        if out.len()>MAX_FILE{return Err("cache exceeds test limit".into());}
    }
    Ok(out)
}
#[cfg(windows)]
fn flush_code(m:&Mmap)->Result<(),Box<dyn std::error::Error>>{
    use std::ffi::c_void;
    #[link(name="kernel32")]
    extern "system"{
        fn GetCurrentProcess()->*mut c_void;
        fn FlushInstructionCache(process:*mut c_void,base:*const c_void,size:usize)->i32;
    }
    if unsafe{FlushInstructionCache(GetCurrentProcess(),m.as_ptr().cast(),m.len())}==0{
        return Err(std::io::Error::last_os_error().into());
    }
    Ok(())
}
#[cfg(not(windows))]
fn flush_code(_: &Mmap)->Result<(),Box<dyn std::error::Error>>{Ok(())}
fn decode_cache(data:&[u8],expected_digest:&str,wanted:&BTreeSet<Vec<u16>>)->Result<BTreeMap<Vec<u16>,Vec<u8>>,Box<dyn std::error::Error>>{
    if data.len()>MAX_FILE||hash(data)!=expected_digest{return Err("cache integrity mismatch".into());}
    let prefix=tag();
    let payload=data.strip_prefix(prefix.as_bytes()).ok_or("cache host/ABI mismatch")?;
    let mut c=Cursor::new(payload);
    if read_u32(&mut c)? as usize!=wanted.len(){return Err("cache block count mismatch".into());}
    let mut blocks=BTreeMap::new();
    for _ in 0..wanted.len(){
        let n=read_u32(&mut c)? as usize;
        if !(1..=64).contains(&n){return Err("invalid cache word count".into());}
        let mut words=Vec::with_capacity(n);
        for _ in 0..n{let mut b=[0;2];c.read_exact(&mut b)?;words.push(u16::from_le_bytes(b));}
        if !wanted.contains(&words)||blocks.contains_key(&words){return Err("cache key mismatch".into());}
        let len=read_u32(&mut c)? as usize;
        if !(1..=MAX_CODE).contains(&len){return Err("invalid cache code length".into());}
        let mut bytes=vec![0;len];c.read_exact(&mut bytes)?;
        blocks.insert(words,bytes);
    }
    if c.position()!=payload.len() as u64{return Err("trailing cache bytes".into());}
    Ok(blocks)
}
pub(super) fn validate(oracle:&str,programs:&str)->Result<(),Box<dyn std::error::Error>>{
    let cases=parse(oracle)?;
    let programs_parsed=dispatch::prepare(programs)?;
    let mut wanted=keys(&cases);
    dispatch::extend_keys(&programs_parsed,&mut wanted);
    let start=Instant::now();
    let bytes=generate(&wanted)?;
    let digest=hash(&bytes);
    println!("AOT: compiled {} blocks, {} bytes, zero relocations, {:.3} ms",wanted.len(),bytes.len(),start.elapsed().as_secs_f64()*1000.);
    // Fresh private temporary directory; digest is transmitted by the trusted parent process.
    // No persistent untrusted cache or user-supplied executable code is used in this experiment.
    let dir=tempfile::tempdir()?;
    let path=dir.path().join("native-cache.bin");
    {
        let mut f=std::fs::OpenOptions::new().write(true).create_new(true).open(&path)?;
        f.write_all(&bytes)?;f.sync_all()?;
    }
    let mut damaged=bytes.clone();let last=damaged.len()-1;damaged[last]^=1;
    if decode_cache(&damaged,&digest,&wanted).is_ok(){return Err("corrupt cache accepted".into());}
    let mut wrong_host=bytes.clone();wrong_host[0]^=1;
    if decode_cache(&wrong_host,&hash(&wrong_host),&wanted).is_ok(){return Err("wrong header accepted".into());}
    let mut truncated=bytes.clone();truncated.pop();
    if decode_cache(&truncated,&hash(&truncated),&wanted).is_ok(){return Err("truncated cache accepted".into());}
    let mut trailing=bytes.clone();trailing.push(0);
    if decode_cache(&trailing,&hash(&trailing),&wanted).is_ok(){return Err("trailing cache accepted".into());}
    println!("PASS: 4 invalid caches rejected before executable mapping");
    let status=std::process::Command::new(std::env::current_exe()?).arg("--aot-reload").arg(oracle).arg(programs).arg(&path).arg(&digest).status()?;
    if !status.success(){return Err(format!("fresh AOT process failed: {status}").into());}
    Ok(())
}
pub(super) fn reload(oracle:&str,programs:&str,path:&str,digest:&str)->Result<(),Box<dyn std::error::Error>>{
    // Only the CI test parent may supply trusted generated bytes/digest. SHA-256 is integrity,
    // not authentication; never treat an attacker-controlled file + digest as trustworthy.
    let cases=parse(oracle)?;
    let start=Instant::now();
    let mut bytes=Vec::new();
    std::fs::File::open(path)?.take(MAX_FILE as u64+1).read_to_end(&mut bytes)?;
    let programs=dispatch::prepare(programs)?;
    let mut wanted=keys(&cases);
    dispatch::extend_keys(&programs,&mut wanted);
    let blocks=decode_cache(&bytes,digest,&wanted)?;
    let mut mapped=BTreeMap::new();
    for (words,code) in blocks{
        let mut mem=MmapMut::map_anon(code.len())?;
        mem.copy_from_slice(&code);
        let mem=mem.make_exec()?; // RW -> RX, never simultaneously writable and executable.
        flush_code(&mem)?;
        mapped.insert(words,mem);
    }
    println!("AOT reload: {} blocks, 0 compiler invocations, {:.3} ms",mapped.len(),start.elapsed().as_secs_f64()*1000.);
    for (i,c) in cases.iter().enumerate(){
        let mem=&mapped[&c.words];
        let f:Native=unsafe{std::mem::transmute(mem.as_ptr())};
        let mut m=Machine{regs:c.input,ram:c.ram_in,fault:0,cycles:c.cycles_in,action:0,argument:0};
        unsafe{invoke_native(f,&mut m,ram_read,ram_write,ram_service);}
        if m.regs!=c.expected||m.ram!=c.ram_out||m.cycles!=c.cycles_out||m.fault!=0||m.action!=0{
            return Err(format!("AOT cached case {i} mismatch").into());
        }
    }
    println!("PASS: {} AOT comparisons in fresh process, no recompilation",cases.len());
    dispatch::validate(&programs,&mapped)?;
    Ok(())
}

// Direct bridge compilation needs no serialized test-cache round trip. Reuse
// the target configuration per thread, but never share executable memory globally.
thread_local!{
    static BRIDGE_ISA:std::cell::RefCell<Option<OwnedTargetIsa>>=std::cell::RefCell::new(None);
}
pub(super) fn compile_bridge(words:&[u16])->Result<Mmap,Box<dyn std::error::Error>>{
    let code=BRIDGE_ISA.with(|slot|->Result<Vec<u8>,Box<dyn std::error::Error>>{
        let mut isa=slot.try_borrow_mut()?;
        if isa.is_none(){*isa=Some(make_isa()?);}
        compile_bytes(isa.as_ref().unwrap().as_ref(),words)
    })?;
    let mut mem=MmapMut::map_anon(code.len())?;
    mem.copy_from_slice(&code);
    let mem=mem.make_exec()?;
    flush_code(&mem)?;
    Ok(mem)
}
pub(super) fn test_direct_bridge()->Result<(),Box<dyn std::error::Error>>{
    let wanted=BTreeSet::from([vec![0xe001,0x7002,0x0009],vec![0xa000,0x0009],vec![0xf120]]);
    let serialized=generate(&wanted)?;
    let expected=decode_cache(&serialized,&hash(&serialized),&wanted)?;
    let start=Instant::now();
    for _ in 0..32{
        for words in &wanted{
            let code=compile_bridge(words)?;
            if &code[..]!=expected[words].as_slice(){
                return Err("direct bridge code differs from serialized AOT code".into());
            }
        }
    }
    if compile_bridge(&[]).is_ok()||compile_bridge(&[0xffff]).is_ok()||
        compile_bridge(&[0xa000]).is_ok(){
        return Err("invalid direct bridge block accepted".into());
    }
    println!("PASS: 96 direct bridge compilations identical to AOT output; {:.3} ms",
        start.elapsed().as_secs_f64()*1000.);
    Ok(())
}
