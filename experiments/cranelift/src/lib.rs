// SPDX-License-Identifier: GPL-2.0-only
// Test-only C ABI bridge. This shared library is a CI fixture.
#![allow(dead_code)]
include!("main.rs");
use std::ffi::c_void;
use std::panic::{catch_unwind,AssertUnwindSafe};
#[no_mangle]
pub extern "C" fn ray2dream_bridge_abi()->u32{5}
#[no_mangle]
pub extern "C" fn ray2dream_bridge_state_size()->usize{std::mem::size_of::<Machine>()}
#[no_mangle]
pub unsafe extern "C" fn ray2dream_bridge_compile(words:*const u16,len:usize)->*mut c_void{
    if words.is_null()||!(1..=64).contains(&len){return std::ptr::null_mut();}
    catch_unwind(AssertUnwindSafe(||{
        let words=unsafe{std::slice::from_raw_parts(words,len)};
        match aot::compile_bridge(words){
            Ok(code)=>Box::into_raw(Box::new(code)).cast::<c_void>(),
            Err(e)=>{eprintln!("bridge compile: {e}");std::ptr::null_mut()}
        }
    })).unwrap_or(std::ptr::null_mut())
}
#[no_mangle]
pub unsafe extern "C" fn ray2dream_bridge_execute(code:*const c_void,state:*mut Machine,read:Option<Read>,write:Option<Write>,service:Option<Service>)->i32{
    let (Some(read),Some(write),Some(service))=(read,write,service) else{return -1;};
    if code.is_null()||state.is_null(){return -1;}
    if unsafe{(*state).fault!=0||(*state).action!=0}{return -1;}
    catch_unwind(AssertUnwindSafe(||{
        let code=unsafe{&*code.cast::<memmap2::Mmap>()};
        let native:Native=unsafe{std::mem::transmute(code.as_ptr())};
        unsafe{invoke_native(native,state,read,write,service);}
        unsafe{(*state).fault as i32}
    })).unwrap_or(-2)
}
#[no_mangle]
pub unsafe extern "C" fn ray2dream_bridge_free(code:*mut c_void){
    if !code.is_null(){drop(unsafe{Box::from_raw(code.cast::<memmap2::Mmap>())});}
}
