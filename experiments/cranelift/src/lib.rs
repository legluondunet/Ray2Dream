// SPDX-License-Identifier: GPL-2.0-only
// Test-only C ABI bridge. This shared library is a CI fixture.
#![allow(dead_code)]
include!("main.rs");
use std::ffi::c_void;
use std::panic::{catch_unwind,AssertUnwindSafe};
#[no_mangle]
pub extern "C" fn ray2dream_bridge_abi()->u32{7}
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

#[repr(C)]
#[derive(Clone,Copy)]
pub struct DiscoveryEntry { kind:u32, pc:u32, words:u32 }
type DiscoveryReport=Vec<DiscoveryEntry>;
const MAX_DISCOVERY_WORDS:usize=8*1024*1024;
const MAX_DISCOVERY_NODES:usize=1_000_000;
#[no_mangle]
pub unsafe extern "C" fn ray2dream_bridge_discover(image:*const u16,len:usize,base:u32,
    seeds:*const u32,seed_count:usize,limit:usize)->*mut c_void{
    if image.is_null()||seeds.is_null()||!(1..=MAX_DISCOVERY_WORDS).contains(&len)||
       !(1..=MAX_DISCOVERY_NODES).contains(&limit)||seed_count==0||seed_count>limit{
        return std::ptr::null_mut();
    }
    catch_unwind(AssertUnwindSafe(||{
        let image=unsafe{std::slice::from_raw_parts(image,len)};
        let seeds=unsafe{std::slice::from_raw_parts(seeds,seed_count)};
        match discovery::discover(image,base,seeds,limit){
            Ok(plan)=>{
                let mut entries:DiscoveryReport=plan.blocks.iter().map(|(&pc,w)|
                    DiscoveryEntry{kind:0,pc,words:w.len() as u32}).collect();
                for (kind,addresses) in [(1,&plan.external),(2,&plan.indirect),
                    (3,&plan.unsupported),(4,&plan.runtime_controls)]{
                    entries.extend(addresses.iter().map(|&pc|DiscoveryEntry{kind,pc,words:0}));
                }
                Box::into_raw(Box::new(entries)).cast::<c_void>()
            }
            Err(e)=>{eprintln!("bridge discovery: {e}");std::ptr::null_mut()}
        }
    })).unwrap_or(std::ptr::null_mut())
}
#[no_mangle]
pub unsafe extern "C" fn ray2dream_bridge_plan_count(plan:*const c_void)->usize{
    if plan.is_null(){return 0;}
    unsafe{(&*plan.cast::<DiscoveryReport>()).len()}
}
#[no_mangle]
pub unsafe extern "C" fn ray2dream_bridge_plan_copy(plan:*const c_void,dest:*mut DiscoveryEntry,count:usize)->i32{
    if plan.is_null()||dest.is_null(){return -1;}
    let entries=unsafe{&*plan.cast::<DiscoveryReport>()};
    if count!=entries.len(){return -1;}
    unsafe{std::ptr::copy_nonoverlapping(entries.as_ptr(),dest,count);}
    0
}
#[no_mangle]
pub unsafe extern "C" fn ray2dream_bridge_plan_free(plan:*mut c_void){
    if !plan.is_null(){drop(unsafe{Box::from_raw(plan.cast::<DiscoveryReport>())});}
}

#[no_mangle]
pub unsafe extern "C" fn ray2dream_bridge_block_span(words:*const u16,len:usize)->u32{
    if words.is_null()||!(1..=64).contains(&len){return 0;}
    catch_unwind(AssertUnwindSafe(||{
        let words=unsafe{std::slice::from_raw_parts(words,len)};
        let (count,delay)=discovery::prefix(words);
        count as u32|if delay{1<<16}else{0}
    })).unwrap_or(0)
}
