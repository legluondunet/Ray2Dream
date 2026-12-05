// SPDX-License-Identifier: GPL-2.0-only
// Internal synthetic-session fixture, NOT enabled in the CHD launcher.
// Key ownership must be established by a trusted caller before any native
// cache can be enabled. An arbitrary file + attacker-supplied key is not trusted.
use super::{aot, BTreeMap};
use sha2::{Digest,Sha256};
use std::io::{Cursor,Read,Write};
use std::path::Path;
use memmap2::Mmap;
type Error=Box<dyn std::error::Error>;
const MAGIC:&[u8]=b"RAY2DREAM-SESSION-1\0";
const MAX_ENTRIES:usize=32768;
struct Session {
    entries:BTreeMap<Vec<u16>,Vec<u8>>,
    size:usize,
    hits:usize,
    generated:usize,
    dirty:bool,
    identity:aot::Identity,
}
fn identity(scope:&[u8;32])->Result<aot::Identity,Error>{
    let mut h=Sha256::new();
    h.update(b"Ray2Dream session cache identity v1");
    h.update(aot::cache_identity()?);
    h.update(scope);
    Ok(h.finalize().into())
}
fn u32_from(c:&mut Cursor<&[u8]>)->Result<usize,Error>{
    let mut b=[0;4];c.read_exact(&mut b)?;Ok(u32::from_le_bytes(b) as usize)
}
fn entry_size(words:&[u16],code:&[u8])->usize{8+words.len()*2+code.len()}
impl Session{
    fn empty(scope:&[u8;32])->Result<Self,Error>{
        Ok(Self{entries:BTreeMap::new(),size:MAGIC.len()+4,hits:0,generated:0,
            dirty:false,identity:identity(scope)?})
    }
    fn read(path:&Path,key:&aot::AuthKey,scope:&[u8;32])->Result<Self,Error>{
        let mut s=Self::empty(scope)?;
        let mut blob=Vec::new();
        std::fs::File::open(path)?.take((aot::MAX_FILE+aot::AUTH_OVERHEAD+1) as u64)
            .read_to_end(&mut blob)?;
        let payload=aot::authenticate(&blob,key,&s.identity)?;
        let bytes=payload.strip_prefix(MAGIC).ok_or("session format mismatch")?;
        let mut c=Cursor::new(bytes);
        let count=u32_from(&mut c)?;
        if count>MAX_ENTRIES{return Err("session entry limit".into());}
        for _ in 0..count{
            let n=u32_from(&mut c)?;
            if !(1..=64).contains(&n){return Err("invalid session word count".into());}
            let mut words=Vec::with_capacity(n);
            for _ in 0..n{let mut b=[0;2];c.read_exact(&mut b)?;words.push(u16::from_le_bytes(b));}
            let len=u32_from(&mut c)?;
            if !(1..=aot::MAX_CODE).contains(&len){return Err("invalid session code length".into());}
            let mut code=vec![0;len];c.read_exact(&mut code)?;
            s.size+=entry_size(&words,&code);
            if s.entries.insert(words,code).is_some(){return Err("duplicate session entry".into());}
        }
        if c.position()!=bytes.len() as u64||s.size!=payload.len(){return Err("invalid session tail".into());}
        Ok(s)
    }
    // Called with exact instruction words from current validated guest RAM.
    // A miss goes through the normal checked code generator, not the disk.
    fn get(&mut self,words:&[u16])->Result<Mmap,Error>{
        if let Some(code)=self.entries.get(words){
            let mapped=aot::map_checked_code(code)?;
            self.hits+=1;return Ok(mapped);
        }
        let code=aot::compile_bridge_bytes(words)?;
        let mapped=aot::map_checked_code(&code)?;
        self.generated+=1;
        let size=entry_size(words,&code);
        if self.entries.len()<MAX_ENTRIES&&self.size+size<=aot::MAX_FILE{
            self.entries.insert(words.to_vec(),code);
            self.size+=size;self.dirty=true;
        }
        Ok(mapped)
    }
    fn save(&mut self,path:&Path,key:&aot::AuthKey)->Result<bool,Error>{
        if !self.dirty{return Ok(false);}
        let mut bytes=Vec::with_capacity(self.size);
        bytes.extend_from_slice(MAGIC);
        bytes.extend_from_slice(&(self.entries.len() as u32).to_le_bytes());
        for (words,code) in &self.entries{
            bytes.extend_from_slice(&(words.len() as u32).to_le_bytes());
            for word in words{bytes.extend_from_slice(&word.to_le_bytes());}
            bytes.extend_from_slice(&(code.len() as u32).to_le_bytes());
            bytes.extend_from_slice(code);
        }
        if bytes.len()!=self.size{return Err("session size mismatch".into());}
        let blob=aot::seal(&bytes,key,&self.identity)?;
        // Same-directory temporary file, synced before replacement. The trusted
        // parent directory and cross-process writer policy are caller concerns.
        let parent=path.parent().ok_or("session parent missing")?;
        let mut file=tempfile::NamedTempFile::new_in(parent)?;
        file.write_all(&blob)?;file.as_file().sync_all()?;
        file.persist(path).map_err(|e|e.error)?;
        self.dirty=false;Ok(true)
    }
}
pub(super) fn self_test()->Result<(),Error>{
    let dir=tempfile::tempdir()?;
    let path=dir.path().join("session.bin");
    let mut key=[0u8;32];getrandom::fill(&mut key).map_err(|e|e.to_string())?;
    let scope:[u8;32]=Sha256::digest(b"independently authored synthetic session").into();
    let mut s=Session::empty(&scope)?;
    let a=[0xe001u16,0x7002,0x0009];
    let b=[0xe007u16,0x000b,0x0009];
    let c=[0xe009u16,0x0009];
    let a_code=s.get(&a)?.to_vec();let b_code=s.get(&b)?.to_vec();
    if s.generated!=2||s.hits!=0||!s.save(&path,&key)?||s.save(&path,&key)?{
        return Err("initial session generation/save counters".into());
    }
    drop(s);
    let mut s=Session::read(&path,&key,&scope)?;
    if s.get(&b)?[..]!=b_code||s.get(&a)?[..]!=a_code||s.hits!=2||s.generated!=0{
        return Err("session cache hit mismatch".into());
    }
    let code=s.get(&c)?;
    let mut machine=super::Machine{regs:[0;super::STATE_WORDS],ram:[0;super::RAM_SIZE],
        fault:0,cycles:0,action:0,argument:0};
    let native:super::Native=unsafe{std::mem::transmute(code.as_ptr())};
    unsafe{super::invoke_native(native,&mut machine,super::ram_read,super::ram_write,super::ram_service);}
    if machine.fault!=0||machine.regs[0]!=9||machine.cycles!=2||s.generated!=1||
        !s.save(&path,&key)?{return Err("session cache miss/update".into());}
    drop(s);
    let mut s=Session::read(&path,&key,&scope)?;
    let code=s.get(&c)?;
    if s.generated!=0||s.hits!=1||s.entries.len()!=3{return Err("updated session cache mismatch".into());}
    machine.regs[0]=0;machine.cycles=0;
    let native:super::Native=unsafe{std::mem::transmute(code.as_ptr())};
    unsafe{super::invoke_native(native,&mut machine,super::ram_read,super::ram_write,super::ram_service);}
    if machine.regs[0]!=9||machine.cycles!=2{return Err("reloaded session execution mismatch".into());}
    let mut wrong_scope=scope;wrong_scope[0]^=1;
    let mut wrong_key=key;wrong_key[0]^=1;
    if Session::read(&path,&key,&wrong_scope).is_ok()||Session::read(&path,&wrong_key,&scope).is_ok(){
        return Err("foreign cache accepted".into());
    }
    let mut damaged=std::fs::read(&path)?;let pos=damaged.len()/2;damaged[pos]^=1;
    std::fs::write(&path,damaged)?;
    if Session::read(&path,&key,&scope).is_ok(){return Err("modified cache accepted".into());}
    println!("PASS: native session cache hits/misses, atomic replacement, scoped identity and modified-cache rejection");
    Ok(())
}
