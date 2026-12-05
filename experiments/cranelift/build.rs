// SPDX-License-Identifier: GPL-2.0-only
// Cache identity is tied to the actual compiler source/dependency graph, not
// a manually maintained version number alone.
use sha2::{Digest,Sha256};
use std::{path::{Path,PathBuf},fs,process::Command};

fn include(h:&mut Sha256,root:&Path,path:&Path){
    println!("cargo:rerun-if-changed={}",path.display());
    let name=path.strip_prefix(root).unwrap().to_string_lossy().replace('\\',"/");
    let bytes=fs::read(path).expect("cache generator input");
    h.update((name.len() as u64).to_le_bytes());h.update(name.as_bytes());
    h.update((bytes.len() as u64).to_le_bytes());h.update(bytes);
}
fn sources(dir:&Path,out:&mut Vec<PathBuf>){
    for item in fs::read_dir(dir).expect("Rust source directory"){
        let path=item.expect("source entry").path();
        if path.is_dir(){sources(&path,out);}
        else if path.extension().and_then(|x|x.to_str())==Some("rs"){out.push(path);}
    }
}
fn main(){
    let root=PathBuf::from(std::env::var_os("CARGO_MANIFEST_DIR").unwrap());
    let mut files=vec![root.join("Cargo.toml"),root.join("Cargo.lock"),root.join("build.rs")];
    sources(&root.join("src"),&mut files);files.sort();
    let mut h=Sha256::new();
    h.update(b"Ray2Dream code generator identity v1");
    for path in &files{include(&mut h,&root,path);}
    for key in ["TARGET","PROFILE","CARGO_ENCODED_RUSTFLAGS"]{
        let value=std::env::var(key).unwrap_or_default();
        h.update(key.as_bytes());h.update((value.len() as u64).to_le_bytes());h.update(value.as_bytes());
    }
    let version=Command::new(std::env::var_os("RUSTC").unwrap()).args(["--version","--verbose"]).output().expect("rustc identity");
    assert!(version.status.success(),"rustc identity failed");
    h.update(version.stdout);
    println!("cargo:rustc-env=RAY2DREAM_GENERATOR_ID={:x}",h.finalize());
}
