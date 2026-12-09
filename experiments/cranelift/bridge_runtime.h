// SPDX-License-Identifier: GPL-2.0-only
#pragma once
// Experimental bridge API shared by the runtime fixture and future dispatcher.
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <chrono>
#include <exception>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <vector>
#include <stdexcept>
#include <type_traits>
#include "dream/runtime/mem/dc_memory.h"
#include "dream/runtime/sh4/ctx.h"
#include "dream/runtime/system.h"
#include "dream/runtime/sh4/ops.h"
#include "dream/runtime/fenv.h"
#ifndef RAY2DREAM_BRIDGE_STATIC
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#endif

namespace ray2dream::cranelift {
using namespace dream;
struct NativeState {
    uint32_t regs[71]{};
    uint8_t test_ram[64]{};
    uint32_t fault=0;
    uint64_t cycles=0;
    uint32_t action=0,argument=0;
};
static_assert(sizeof(NativeState)==368 && offsetof(NativeState,cycles)==352 && offsetof(NativeState,action)==360);
// Opt-in sampled host timings. No clock reads on the unprofiled path.
using ProfileClock=std::chrono::steady_clock;
inline uint64_t profile_ns(ProfileClock::time_point begin){
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
        ProfileClock::now()-begin).count());
}
struct ProfileSample {
    uint64_t lookup_ns=0,pack_ns=0,native_ns=0,sync_ns=0,bus_ns=0,bus_calls=0;
};
struct NativeProfile {
    static constexpr uint64_t interval=4093;
    uint64_t attempts=0,samples=0,compile_calls=0,compile_ns=0;
    ProfileSample totals;
    bool sample_next() noexcept{return (++attempts%interval)==1;}
    void record(const ProfileSample& s) noexcept{
        ++samples;totals.lookup_ns+=s.lookup_ns;totals.pack_ns+=s.pack_ns;
        totals.native_ns+=s.native_ns;totals.sync_ns+=s.sync_ns;
        totals.bus_ns+=s.bus_ns;totals.bus_calls+=s.bus_calls;
    }
};
struct Frame {
    NativeState state;
    mem::DcMemory* bus=nullptr;
    sh4::Ctx* live=nullptr;
    std::exception_ptr* deferred=nullptr; // optional C++ exception storage, never passed to Rust
    ProfileSample* profile=nullptr; // C++-only timing for a sampled block
};
static_assert(std::is_standard_layout_v<Frame> && offsetof(Frame,state)==0);
struct DiscoveryEntry {
    enum Kind:uint32_t { Block=0, External=1, Indirect=2, Unsupported=3, RuntimeControl=4 };
    uint32_t kind,pc,words;
};
static_assert(sizeof(DiscoveryEntry)==12 && std::is_standard_layout_v<DiscoveryEntry>);
using Read=uint32_t(*)(NativeState*,uint32_t,uint32_t);
using Write=void(*)(NativeState*,uint32_t,uint32_t,uint32_t);
using Service=void(*)(NativeState*,uint32_t,uint32_t,uint32_t);
#ifdef RAY2DREAM_BRIDGE_STATIC
extern "C" uint32_t ray2dream_bridge_abi();
extern "C" size_t ray2dream_bridge_state_size();
extern "C" void* ray2dream_bridge_compile(const uint16_t*,size_t);
extern "C" uint32_t ray2dream_bridge_block_span(const uint16_t*,size_t);
extern "C" int ray2dream_bridge_execute(const void*,NativeState*,Read,Write,Service);
extern "C" void ray2dream_bridge_free(void*);
extern "C" void* ray2dream_bridge_discover(const uint16_t*,size_t,uint32_t,const uint32_t*,size_t,size_t);
extern "C" size_t ray2dream_bridge_plan_count(const void*);
extern "C" int ray2dream_bridge_plan_copy(const void*,DiscoveryEntry*,size_t);
extern "C" void ray2dream_bridge_plan_free(void*);
#endif
struct Api {
#ifndef RAY2DREAM_BRIDGE_STATIC
#ifdef _WIN32
    HMODULE handle;
#else
    void* handle;
#endif
#endif
    uint32_t(*abi)();
    size_t(*size)();
    void*(*compile)(const uint16_t*,size_t);
    uint32_t(*block_span)(const uint16_t*,size_t);
    int(*execute)(const void*,NativeState*,Read,Write,Service);
    void(*free_code)(void*);
    void*(*discover)(const uint16_t*,size_t,uint32_t,const uint32_t*,size_t,size_t);
    size_t(*plan_count)(const void*);
    int(*plan_copy)(const void*,DiscoveryEntry*,size_t);
    void(*plan_free)(void*);
    #ifndef RAY2DREAM_BRIDGE_STATIC
    template<class T> T symbol(const char* name){
#ifdef _WIN32
        auto p=GetProcAddress(handle,name);
#else
        auto p=dlsym(handle,name);
#endif
        if(!p)throw std::runtime_error(name);
        return reinterpret_cast<T>(p);
    }
    #endif
    explicit Api(const char* path){
#ifdef RAY2DREAM_BRIDGE_STATIC
        (void)path;
        abi=&ray2dream_bridge_abi;size=&ray2dream_bridge_state_size;
        compile=&ray2dream_bridge_compile;block_span=&ray2dream_bridge_block_span;execute=&ray2dream_bridge_execute;
        free_code=&ray2dream_bridge_free;
        discover=&ray2dream_bridge_discover;plan_count=&ray2dream_bridge_plan_count;
        plan_copy=&ray2dream_bridge_plan_copy;plan_free=&ray2dream_bridge_plan_free;
#else
#ifdef _WIN32
        handle=LoadLibraryA(path);
#else
        handle=dlopen(path,RTLD_NOW|RTLD_LOCAL);
#endif
        if(!handle)throw std::runtime_error("cannot load Rust bridge");
        abi=symbol<decltype(abi)>("ray2dream_bridge_abi");
        size=symbol<decltype(size)>("ray2dream_bridge_state_size");
        compile=symbol<decltype(compile)>("ray2dream_bridge_compile");
        block_span=symbol<decltype(block_span)>("ray2dream_bridge_block_span");
        execute=symbol<decltype(execute)>("ray2dream_bridge_execute");
        free_code=symbol<decltype(free_code)>("ray2dream_bridge_free");
        discover=symbol<decltype(discover)>("ray2dream_bridge_discover");
        plan_count=symbol<decltype(plan_count)>("ray2dream_bridge_plan_count");
        plan_copy=symbol<decltype(plan_copy)>("ray2dream_bridge_plan_copy");
        plan_free=symbol<decltype(plan_free)>("ray2dream_bridge_plan_free");
#endif
        if(abi()!=7||size()!=sizeof(NativeState))throw std::runtime_error("bridge ABI mismatch");
    }
    // Pool owns only weak references. A plan owns its compiled code, and Api
    // must outlive all plans and returned handles (single runtime thread).
    std::shared_ptr<void> acquire(const std::vector<uint16_t>& words);
    bool profile_enabled=false;
    bool lookup_cache_enabled=true;
    uint64_t lookup_cache_hits=0,lookup_cache_misses=0;
    NativeProfile profile;
    size_t pool_compilations()const noexcept{return pool_compilations_;}
    size_t pool_hits()const noexcept{return pool_hits_;}
    Api(const Api&)=delete;
    Api& operator=(const Api&)=delete;
    ~Api(){
#ifndef RAY2DREAM_BRIDGE_STATIC
#ifdef _WIN32
        FreeLibrary(handle);
#else
        dlclose(handle);
#endif
#endif
    }
private:
    std::map<std::vector<uint16_t>,std::weak_ptr<void>> code_pool_;
    size_t pool_compilations_=0,pool_hits_=0;
};
// CPU state and bus callbacks. Device failures must not unwind through Rust.
NativeState pack(const sh4::Ctx& c);
void unpack(const NativeState& s,sh4::Ctx& c);
uint32_t read_bus(NativeState* s,uint32_t addr,uint32_t width) noexcept;
void write_bus(NativeState* s,uint32_t addr,uint32_t width,uint32_t val) noexcept;
void cpu_service(NativeState* s,uint32_t op,uint32_t n,uint32_t m) noexcept;
// Returns 0 on normal completion, 10 on exception-handler return, otherwise failure.
int execute_live(Api& api,const void* code,System& sys,ProfileSample* sample=nullptr);
} // namespace ray2dream::cranelift
