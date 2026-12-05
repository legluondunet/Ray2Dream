// SPDX-License-Identifier: GPL-2.0-only
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <type_traits>
#include "dream/runtime/mem/dc_memory.h"
#include "dream/runtime/devinterp/interpreter.h"
#include "dream/runtime/sh4/ctx.h"
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#endif
using namespace dream;
struct NativeState {
    uint32_t regs[71]{};
    uint8_t test_ram[64]{};
    uint32_t fault=0;
    uint64_t cycles=0;
};
static_assert(sizeof(NativeState)==360 && offsetof(NativeState,cycles)==352);
struct Frame {
    NativeState state;
    mem::DcMemory* bus=nullptr;
};
static_assert(std::is_standard_layout_v<Frame> && offsetof(Frame,state)==0);
using Read=uint32_t(*)(NativeState*,uint32_t,uint32_t);
using Write=void(*)(NativeState*,uint32_t,uint32_t,uint32_t);
struct Api {
#ifdef _WIN32
    HMODULE handle;
#else
    void* handle;
#endif
    uint32_t(*abi)();
    size_t(*size)();
    void*(*compile)(const uint16_t*,size_t);
    int(*execute)(const void*,NativeState*,Read,Write);
    void(*free_code)(void*);
    template<class T> T symbol(const char* name){
#ifdef _WIN32
        auto p=GetProcAddress(handle,name);
#else
        auto p=dlsym(handle,name);
#endif
        if(!p)throw std::runtime_error(name);
        return reinterpret_cast<T>(p);
    }
    explicit Api(const char* path){
#ifdef _WIN32
        handle=LoadLibraryA(path);
#else
        handle=dlopen(path,RTLD_NOW|RTLD_LOCAL);
#endif
        if(!handle)throw std::runtime_error("cannot load Rust bridge");
        abi=symbol<decltype(abi)>("ray2dream_bridge_abi");
        size=symbol<decltype(size)>("ray2dream_bridge_state_size");
        compile=symbol<decltype(compile)>("ray2dream_bridge_compile");
        execute=symbol<decltype(execute)>("ray2dream_bridge_execute");
        free_code=symbol<decltype(free_code)>("ray2dream_bridge_free");
        if(abi()!=2||size()!=sizeof(NativeState))throw std::runtime_error("bridge ABI mismatch");
    }
    ~Api(){
#ifdef _WIN32
        FreeLibrary(handle);
#else
        dlclose(handle);
#endif
    }
};
static uint32_t read_bus(NativeState* s,uint32_t addr,uint32_t width) noexcept{
    auto& bus=*reinterpret_cast<Frame*>(s)->bus;
    try{
        const auto faults=bus.faults().total();
        uint32_t val=0;
        switch(width){
        case 1:val=bus.read8(addr);break;
        case 2:val=bus.read16(addr);break;
        case 4:val=bus.read32(addr);break;
        default:s->fault=1;return 0;
        }
        if(bus.faults().total()!=faults)s->fault=1;
        return val;
    }catch(...){s->fault=1;return 0;}
}
static void write_bus(NativeState* s,uint32_t addr,uint32_t width,uint32_t val) noexcept{
    auto& bus=*reinterpret_cast<Frame*>(s)->bus;
    try{
        const auto faults=bus.faults().total();
        switch(width){
        case 1:bus.write8(addr,uint8_t(val));break;
        case 2:bus.write16(addr,uint16_t(val));break;
        case 4:bus.write32(addr,val);break;
        case 0:if((addr&0xfc000000u)!=0xe0000000u){s->fault=1;return;}bus.sq_flush(addr);break;
        default:s->fault=1;return;
        }
        if(bus.faults().total()!=faults)s->fault=1;
    }catch(...){s->fault=1;}
}
static NativeState pack(const sh4::Ctx& c){
    NativeState s{};
    for(unsigned i=0;i<16;++i){
        s.regs[i]=c.r[i];s.regs[19+i]=std::bit_cast<uint32_t>(c.fr[i]);
        s.regs[37+i]=std::bit_cast<uint32_t>(c.xf[i]);
    }
    s.regs[16]=c.t;s.regs[17]=c.pc;s.regs[18]=c.pr;
    s.regs[35]=c.fpul;s.regs[36]=c.fpscr;s.regs[53]=c.gbr;
    s.regs[54]=c.mach;s.regs[55]=c.macl;s.regs[56]=c.sr&~sh4::SR_T;
    s.regs[57]=c.vbr;s.regs[58]=c.ssr;s.regs[59]=c.spc;s.regs[60]=c.dbr;s.regs[61]=c.sgr;
    for(unsigned i=0;i<8;++i)s.regs[62+i]=c.r_bank[i];
    s.regs[70]=c.next_event==0;s.cycles=c.cycles;return s;
}
static void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
struct Device final:mem::MmioHandler{
    uint32_t value=0;unsigned reads=0,writes=0;
    uint32_t read(uint32_t,unsigned width)override{
        require(width==4,"MMIO read width");++reads;return value;
    }
    void write(uint32_t,uint32_t v,unsigned width)override{
        require(width==4,"MMIO write width");++writes;value=v;
    }
};
static void test_store_queue(Api& api){
    constexpr uint16_t words[]={0x0183,0x0009};
    constexpr uint32_t pc=0x8c010000;
    void* code=api.compile(words,2);require(code,"PREF compile");
    mem::DcMemory ref,bus;
    for(unsigned q=0;q<2;++q){
        ref.set_qacr(q,12);bus.set_qacr(q,12);
        for(unsigned trial=0;trial<32;++trial){
            const uint32_t addr=0xe0020000+q*32+trial*64;
            const uint32_t dest=0x8c020000+q*32+trial*64;
            for(unsigned i=0;i<8;++i){
                const uint32_t val=0x12340000u+q*0x10000u+trial*8+i;
                ref.sq_write32(addr+4*i,val);bus.sq_write32(addr+4*i,val);
            }
            sh4::Ctx ctx{};ctx.pc=pc;ctx.r[1]=addr;ctx.next_event=std::numeric_limits<uint64_t>::max();
            ref.write16(pc,words[0]);ref.write16(pc+2,words[1]);
            Frame f{pack(ctx),&bus};
            devinterp::Options opts;opts.call_translated=false;opts.max_instructions=2;
            devinterp::Stats stats;
            require(devinterp::run(ctx,ref,pc+0x100,opts,&stats)==devinterp::Stop::StepLimit,"PREF reference");
            require(api.execute(code,&f.state,read_bus,write_bus)==0,"PREF native");
            auto expected=pack(ctx);
            for(unsigned i=0;i<71;++i)require(f.state.regs[i]==expected.regs[i],"PREF state");
            require(f.state.cycles==expected.cycles,"PREF cycles");
            for(unsigned i=0;i<8;++i)require(bus.read32(dest+4*i)==ref.read32(dest+4*i)&&
                 bus.read32(dest+4*i)==0x12340000u+q*0x10000u+trial*8+i,"PREF burst mismatch");
        }
    }
    require(bus.faults().total()==0&&ref.faults().total()==0,"store queue bus fault");
    api.free_code(code);
    std::cout<<"PASS: 64 AOT store-queue flush comparisons (both queues, 32-byte RAM bursts)\n";
}

int main(int argc,char** argv){
    try{
        require(argc==2,"usage: runtime-bridge-test <shared-library>");
        Api api(argv[1]);
        mem::DcMemory oracle,bus;
        Device ref_device,device;
        constexpr uint32_t mmio=0x005f7000;
        oracle.map_mmio(mmio,mmio+4,&ref_device);bus.map_mmio(mmio,mmio+4,&device);
        constexpr uint32_t pc=0x8c010000;
        constexpr std::array<uint16_t,3> words={0x2122,0x6342,0x0009};
        void* code=api.compile(words.data(),words.size());
        require(code,"AOT compilation failed");
        constexpr std::array<std::array<uint32_t,2>,4> addresses={{{0x8c020000,0xac020000},
            {0x84000020,0x84000020},{0x80800020,0x80800020},{mmio,mmio}}};
        unsigned count=0;
        for(auto pair:addresses)for(unsigned trial=0;trial<32;++trial){
            sh4::Ctx c{};c.pc=pc;c.next_event=std::numeric_limits<uint64_t>::max();
            c.r[1]=pair[0];c.r[2]=0x12345678u^(trial*0x01010101u);c.r[4]=pair[1];
            c.cycles=100+trial;c.t=trial&1;
            for(unsigned i=0;i<words.size();++i)oracle.write16(pc+2*i,words[i]);
            Frame f{pack(c),&bus};
            devinterp::Options opts;opts.call_translated=false;opts.max_instructions=words.size();
            devinterp::Stats stats;
            const auto stop=devinterp::run(c,oracle,pc+0x100,opts,&stats);
            require(stop==devinterp::Stop::StepLimit&&stats.instructions==words.size(),"reference stop");
            require(api.execute(code,&f.state,read_bus,write_bus)==0,"native bus fault");
            const auto expected=pack(c);
            for(unsigned i=0;i<71;++i)require(f.state.regs[i]==expected.regs[i],"register mismatch");
            require(f.state.cycles==expected.cycles,"cycle mismatch");
            require(c.r[3]==c.r[2],"reference load mismatch");
            if(pair[0]!=mmio)require(bus.read32(pair[1])==oracle.read32(pair[1]),"memory mismatch");
            ++count;
        }
        require(device.reads==32&&device.writes==32&&device.value==ref_device.value
            &&device.reads==ref_device.reads&&device.writes==ref_device.writes,"MMIO mismatch");
        require(bus.faults().total()==0&&oracle.faults().total()==0,"unexpected unmapped access");
        api.free_code(code);
        constexpr std::array<uint16_t,2> bad={0x6312,0xe401};
        code=api.compile(bad.data(),bad.size());require(code,"fault probe compile");
        Frame f{};f.bus=&bus;f.state.regs[1]=mmio;f.state.regs[4]=42;
        bus.on_device_access=[](){throw std::runtime_error("test callback failure");};
        require(api.execute(code,&f.state,read_bus,write_bus)==1,"callback fault not contained");
        require(f.state.regs[4]==42&&f.state.cycles==1,"execution continued after fault");
        bus.on_device_access={};
        api.free_code(code);
        constexpr uint16_t invalid=0xffff;
        require(api.compile(&invalid,1)==nullptr,"invalid opcode accepted");
        std::cout<<"PASS: "<<count<<" AOT comparisons on DcMemory (RAM aliases, VRAM, ARAM, MMIO); one compiled block reused\n";
        std::cout<<"PASS: MMIO callback exception contained and invalid opcode rejected\n";
        test_store_queue(api);
        return 0;
    }catch(const std::exception& e){std::cerr<<"runtime bridge: "<<e.what()<<"\n";return 1;}
}
