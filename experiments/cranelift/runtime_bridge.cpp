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
using namespace dream;
struct NativeState {
    uint32_t regs[71]{};
    uint8_t test_ram[64]{};
    uint32_t fault=0;
    uint64_t cycles=0;
    uint32_t action=0,argument=0;
};
static_assert(sizeof(NativeState)==368 && offsetof(NativeState,cycles)==352 && offsetof(NativeState,action)==360);
struct Frame {
    NativeState state;
    mem::DcMemory* bus=nullptr;
    sh4::Ctx* live=nullptr;
};
static_assert(std::is_standard_layout_v<Frame> && offsetof(Frame,state)==0);
using Read=uint32_t(*)(NativeState*,uint32_t,uint32_t);
using Write=void(*)(NativeState*,uint32_t,uint32_t,uint32_t);
using Service=void(*)(NativeState*,uint32_t,uint32_t,uint32_t);
#ifdef RAY2DREAM_BRIDGE_STATIC
extern "C" uint32_t ray2dream_bridge_abi();
extern "C" size_t ray2dream_bridge_state_size();
extern "C" void* ray2dream_bridge_compile(const uint16_t*,size_t);
extern "C" int ray2dream_bridge_execute(const void*,NativeState*,Read,Write,Service);
extern "C" void ray2dream_bridge_free(void*);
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
    int(*execute)(const void*,NativeState*,Read,Write,Service);
    void(*free_code)(void*);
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
        compile=&ray2dream_bridge_compile;execute=&ray2dream_bridge_execute;
        free_code=&ray2dream_bridge_free;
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
        execute=symbol<decltype(execute)>("ray2dream_bridge_execute");
        free_code=symbol<decltype(free_code)>("ray2dream_bridge_free");
#endif
        if(abi()!=5||size()!=sizeof(NativeState))throw std::runtime_error("bridge ABI mismatch");
    }
    ~Api(){
#ifndef RAY2DREAM_BRIDGE_STATIC
#ifdef _WIN32
        FreeLibrary(handle);
#else
        dlclose(handle);
#endif
#endif
    }
};
static void cpu_service(NativeState* s,uint32_t op,uint32_t n,uint32_t m) noexcept{
    if(n>=16||m>=16){s->fault=5;return;}
    try{
        if(op==2){dream::fenv::apply(dream::fenv::from_fpscr(s->regs[36]));return;}
        if(op==0){
            auto a=std::bit_cast<float>(s->regs[19]);
            auto b=std::bit_cast<float>(s->regs[19+m]);
            auto c=std::bit_cast<float>(s->regs[19+n]);
            s->regs[19+n]=std::bit_cast<uint32_t>(sh4::fmac(a,b,c));
        }else if(op==1&&n%2==0){
            const auto& e=sh4::detail::fsca_table()[s->regs[35]&0xffffu];
            s->regs[19+n]=std::bit_cast<uint32_t>(e.s);
            s->regs[19+n+1]=std::bit_cast<uint32_t>(e.c);
        }else s->fault=5;
    }catch(...){s->fault=5;}
}
static NativeState pack(const sh4::Ctx& c);
static void unpack(const NativeState& s,sh4::Ctx& c){
    for(unsigned i=0;i<16;++i){
        c.r[i]=s.regs[i];c.fr[i]=std::bit_cast<float>(s.regs[19+i]);
        c.xf[i]=std::bit_cast<float>(s.regs[37+i]);
    }
    c.t=s.regs[16];c.pc=s.regs[17];c.pr=s.regs[18];
    c.fpul=s.regs[35];c.fpscr=s.regs[36];c.gbr=s.regs[53];
    c.mach=s.regs[54];c.macl=s.regs[55];c.sr=s.regs[56]|c.t;
    c.vbr=s.regs[57];c.ssr=s.regs[58];c.spc=s.regs[59];c.dbr=s.regs[60];c.sgr=s.regs[61];
    for(unsigned i=0;i<8;++i)c.r_bank[i]=s.regs[62+i];
    if(s.regs[70])c.next_event=0;
    c.cycles=s.cycles;
}
// A scheduler event may update the deadline, but must not silently replace the guest CPU.
static bool sync_after(NativeState* s,Frame& frame){
    if(!frame.live)return true;
    auto current=pack(*frame.live);
    for(unsigned i=0;i<70;++i)if(current.regs[i]!=s->regs[i]){s->fault=4;return false;}
    if(current.cycles!=s->cycles){s->fault=4;return false;}
    s->regs[70]=current.regs[70];
    return true;
}
static uint32_t read_bus(NativeState* s,uint32_t addr,uint32_t width) noexcept{
    auto& frame=*reinterpret_cast<Frame*>(s);
    auto& bus=*frame.bus;
    try{
        if(frame.live)unpack(*s,*frame.live);
        const auto faults=bus.faults().total();
        uint32_t val=0;
        switch(width){
        case 1:val=bus.read8(addr);break;
        case 2:val=bus.read16(addr);break;
        case 4:val=bus.read32(addr);break;
        default:s->fault=1;return 0;
        }
        if(bus.faults().total()!=faults)s->fault=1;
        sync_after(s,frame);
        return val;
    }catch(...){s->fault=1;return 0;}
}
static void write_bus(NativeState* s,uint32_t addr,uint32_t width,uint32_t val) noexcept{
    auto& frame=*reinterpret_cast<Frame*>(s);
    auto& bus=*frame.bus;
    try{
        if(frame.live)unpack(*s,*frame.live);
        const auto faults=bus.faults().total();
        switch(width){
        case 1:bus.write8(addr,uint8_t(val));break;
        case 2:bus.write16(addr,uint16_t(val));break;
        case 4:bus.write32(addr,val);break;
        case 0:if((addr&0xfc000000u)!=0xe0000000u){s->fault=1;return;}bus.sq_flush(addr);break;
        default:s->fault=1;return;
        }
        if(bus.faults().total()!=faults)s->fault=1;
        sync_after(s,frame);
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
            require(api.execute(code,&f.state,read_bus,write_bus,cpu_service)==0,"PREF native");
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

// CPU state is committed only on successful block completion.
static int execute_live(Api& api,const void* code,System& sys){
    Frame f{pack(sys.ctx),&sys.memory,&sys.ctx};
    int status=api.execute(code,&f.state,read_bus,write_bus,cpu_service);
    if(status!=0)return status;
    auto& ctx=sys.ctx;
    unpack(f.state,ctx);dream::fenv::apply(dream::fenv::from_fpscr(ctx.fpscr));
    // Native execution is over: these C++ hooks may throw NonLocalReturn safely.
    switch(f.state.action){
    case 0:return 0;
    case 1:return sh4::rte(ctx,sys.memory)?10:0;
    case 2:{
        const uint32_t resume=ctx.pc+2;
        sh4::trapa(ctx,sys.memory,f.state.argument);
        ctx.pc=resume;return 0;
    }
    case 3:{
        const uint32_t resume=ctx.pc+2;
        if(ctx.next_event==std::numeric_limits<uint64_t>::max())return 6;
        if(ctx.cycles<ctx.next_event)ctx.cycles=ctx.next_event;
        sh4::deliver_irq(ctx,sys.memory);ctx.pc=resume;return 0;
    }
    default:return 6;
    }
}
struct ClockDevice final:mem::MmioHandler{
    System& sys;
    std::array<uint64_t,2> cycles{};
    std::array<uint32_t,2> pcs{};
    unsigned count=0;
    uint32_t value=0;
    bool fired=false;
    explicit ClockDevice(System& s):sys(s){}
    void observe(){
        require(count<2,"unexpected clock device access");
        cycles[count]=sys.sched.now();pcs[count]=sys.ctx.pc;++count;
        require(sys.ctx.cycles==sys.sched.now(),"stale live CPU clock");
    }
    uint32_t read(uint32_t,unsigned width)override{
        require(width==4,"clock read width");observe();
        return value+(fired?0x100u:0u);
    }
    void write(uint32_t,uint32_t v,unsigned width)override{
        require(width==4,"clock write width");observe();value=v;
    }
};
struct ClockResult{NativeState state;std::array<uint64_t,2> cycles;std::array<uint32_t,2> pcs;uint64_t event_cycle;};
static ClockResult clock_run(Api& api,const void* code,bool native,uint32_t trial){
    System sys;sys.install();
    auto& ctx=sys.ctx;
    constexpr uint32_t pc=0x8c010000,mmio=0x005f7000;
    constexpr uint16_t words[]={0xe205,0x7201,0x2122,0x7201,0x6342};
    ClockDevice dev(sys);sys.memory.map_mmio(mmio,mmio+4,&dev);
    ctx.pc=pc;ctx.r[1]=mmio;ctx.r[4]=mmio;
    ctx.cycles=uint64_t(trial)*16;ctx.next_event=std::numeric_limits<uint64_t>::max();
    sys.sched.advance_to(ctx.cycles);
    uint64_t event_cycle=0;
    auto id=sys.sched.add("bridge-clock-test",[&](uint64_t now,uint64_t){dev.fired=true;event_cycle=now;});
    sys.sched.request(id,4);
    if(native){
        require(execute_live(api,code,sys)==0,"native clock block");
    }else{
        for(unsigned i=0;i<5;++i)sys.memory.write16(pc+2*i,words[i]);
        devinterp::Options opts;opts.call_translated=false;opts.max_instructions=5;
        devinterp::Stats stats;
        require(devinterp::run(ctx,sys.memory,pc+0x100,opts,&stats)==devinterp::Stop::StepLimit,"clock reference");
    }
    require(dev.count==2&&dev.fired&&ctx.r[3]==0x106,"device/event result");
    require(dev.cycles[0]==uint64_t(trial)*16+3&&dev.cycles[1]==uint64_t(trial)*16+5,"MMIO cycle timing");
    require(dev.pcs[0]==pc+4&&dev.pcs[1]==pc+8,"MMIO PC timing");
    require(event_cycle==uint64_t(trial)*16+4,"scheduler deadline");
    return {pack(ctx),dev.cycles,dev.pcs,event_cycle};
}
static void test_clock(Api& api){
    constexpr uint16_t words[]={0xe205,0x7201,0x2122,0x7201,0x6342};
    void* code=api.compile(words,5);require(code,"clock block compile");
    for(unsigned trial=0;trial<32;++trial){
        auto expected=clock_run(api,code,false,trial);
        auto actual=clock_run(api,code,true,trial);
        for(unsigned i=0;i<71;++i)require(actual.state.regs[i]==expected.state.regs[i],"clock state mismatch");
        require(actual.state.cycles==expected.state.cycles&&actual.cycles==expected.cycles&&
            actual.pcs==expected.pcs&&actual.event_cycle==expected.event_cycle,"scheduler comparison mismatch");
    }
    api.free_code(code);
    std::cout<<"PASS: 32 System scheduler/MMIO comparisons, live CPU context synchronized\n";
}
// Poll only outside native code. A test handler acknowledges the interrupt using a mapped
// register and executes RTE via the existing interpreter; the tested main blocks are native.
struct Ack final:mem::MmioHandler{
    System& sys;unsigned count=0;
    explicit Ack(System& s):sys(s){}
    uint32_t read(uint32_t,unsigned)override{return 0;}
    void write(uint32_t,uint32_t,unsigned)override{++count;sys.intc.set_pending(sh4::Irq::Irl9,false);}
};
static void test_irq_boundary(Api& api){
    constexpr uint16_t first[]={0x7001,0x0009},second[]={0x7002,0x0009};
    void* a=api.compile(first,2);void* b=api.compile(second,2);require(a&&b,"IRQ blocks compile");
    for(unsigned trial=0;trial<16;++trial){
        System sys;sys.install();sys.interpret_all=true;
        auto& ctx=sys.ctx;
        constexpr uint32_t pc=0x8c010000,vbr=0x8c030000,mmio=0x005f7000;
        Ack ack(sys);sys.memory.map_mmio(mmio,mmio+4,&ack);
        ctx.pc=pc;ctx.vbr=vbr;ctx.r[0]=trial;ctx.r[15]=0x8c0ff000;
        ctx.sr=sh4::SR_MD;ctx.next_event=2;ctx.r_bank[1]=mmio;ctx.r_bank[2]=1;
        // MOV.L R2,@R1; RTE; NOP. The handler uses the banked registers.
        sys.memory.write16(vbr+0x600,0x2122);sys.memory.write16(vbr+0x602,0x002b);
        sys.memory.write16(vbr+0x604,0x0009);
        auto id=sys.sched.add("bridge-irq",[&](uint64_t,uint64_t){sys.intc.set_pending(sh4::Irq::Irl9,true);});
        sys.sched.request(id,2);
        require(execute_live(api,a,sys)==0&&ctx.pc==pc+4,"first IRQ block");
        if(ctx.cycles>=ctx.next_event)sys.on_poll(ctx,sys.memory);
        require(sys.interrupts_delivered==1&&ack.count==1&&sys.nesting==0,"IRQ acknowledgement");
        require(ctx.pc==pc+4&&ctx.r[0]==trial+1&&ctx.sr==sh4::SR_MD,"IRQ context restored");
        require(execute_live(api,b,sys)==0&&ctx.pc==pc+8&&ctx.r[0]==trial+3,"native resume");
    }
    api.free_code(a);api.free_code(b);
    std::cout<<"PASS: 16 native block boundary IRQ deliveries and resumes (reference handler)\n";
}

static void test_fpu_services(Api& api){
    // System fixtures set Katana's FP environment; restore nearest for this test.
    dream::fenv::reset_host();
    constexpr uint32_t pc=0x8c010000;
    mem::DcMemory ref,bus;
    std::array<void*,8> codes{};
    for(unsigned n=0;n<16;n+=2){
        const uint16_t word=uint16_t(0xf0fd|(n<<8));
        codes[n/2]=api.compile(&word,1);require(codes[n/2],"FSCA compile");
    }
    for(unsigned angle=0;angle<65536;++angle){
        const unsigned n=2*(angle%8);
        const uint16_t word=uint16_t(0xf0fd|(n<<8));
        sh4::Ctx ctx{};ctx.pc=pc;ctx.fpul=0xabcd0000u|angle;
        ctx.fpscr=(angle&8?sh4::FPSCR_FR:0)|(angle&16?sh4::FPSCR_SZ:0);
        ctx.next_event=std::numeric_limits<uint64_t>::max();
        ref.write16(pc,word);Frame f{pack(ctx),&bus};
        devinterp::Options opts;opts.call_translated=false;opts.max_instructions=1;
        devinterp::Stats stats;
        require(devinterp::run(ctx,ref,pc+0x100,opts,&stats)==devinterp::Stop::StepLimit,"FSCA reference");
        require(api.execute(codes[n/2],&f.state,read_bus,write_bus,cpu_service)==0,"FSCA native");
        auto expected=pack(ctx);
        for(unsigned i=0;i<71;++i)require(f.state.regs[i]==expected.regs[i],"FSCA bit pattern");
        require(f.state.cycles==expected.cycles,"FSCA cycles");
    }
    for(void* code:codes)api.free_code(code);
    std::cout<<"PASS: 65536 FSCA angles match reference table, all eight register pairs\n";
}

static void test_reset_fpscr(Api& api){
    constexpr uint16_t words[]={0xf123};
    void* code=api.compile(words,1);require(code,"reset FPSCR compile");
    mem::DcMemory ref,bus;
    constexpr uint32_t pc=0x8c010000;
    for(unsigned trial=0;trial<32;++trial){
        sh4::Ctx ctx{};ctx.pc=pc;ctx.fpscr=dream::fenv::kKatanaDefaultFpscr;
        ctx.fr[1]=std::bit_cast<float>(0x3f800001u+trial);ctx.fr[2]=3.0f;
        ctx.next_event=std::numeric_limits<uint64_t>::max();
        ref.write16(pc,words[0]);Frame frame{pack(ctx),&bus};
        dream::fenv::apply(dream::fenv::from_fpscr(ctx.fpscr));
        devinterp::Options opts;opts.call_translated=false;opts.max_instructions=1;
        devinterp::Stats stats;
        require(devinterp::run(ctx,ref,pc+0x100,opts,&stats)==devinterp::Stop::StepLimit,"reset FPSCR oracle");
        dream::fenv::reset_host();auto before=dream::fenv::current();
        require(api.execute(code,&frame.state,read_bus,write_bus,cpu_service)==0,"reset FPSCR native");
        require(dream::fenv::current()==before,"host FP mode leaked through bridge");
        auto expected=pack(ctx);
        for(unsigned i=0;i<71;++i)require(frame.state.regs[i]==expected.regs[i],"reset FPSCR mismatch");
        require(frame.state.cycles==expected.cycles,"reset FPSCR cycles");
    }
    api.free_code(code);
    std::cout<<"PASS: 32 Katana reset FPSCR comparisons, host rounding mode restored\n";
}

struct ControlResult{NativeState state;uint32_t tra,expevt;uint64_t traps,event_cycle;};
static ControlResult control_run(Api& api,const void* code,bool native,unsigned kind,unsigned trial){
    System sys;sys.install();sys.interpret_all=true;
    auto& ctx=sys.ctx;
    constexpr uint32_t pc=0x8c010000,vbr=0x8c030000;
    ctx.pc=pc;ctx.vbr=vbr;ctx.r[0]=trial;ctx.r_bank[0]=trial+100;
    ctx.r[15]=0x8c0ff000;ctx.next_event=std::numeric_limits<uint64_t>::max();
    ctx.sr=sh4::SR_MD;ctx.t=trial&1;
    uint64_t event_cycle=0;
    unsigned steps=1;
    if(kind==0){
        sys.memory.write16(pc,0xc312);
        sys.memory.write16(vbr+0x100,0x7003);
        sys.memory.write16(vbr+0x102,0x002b);sys.memory.write16(vbr+0x104,0x0009);
    }else if(kind==1){
        steps=2;ctx.sr=sh4::SR_MD|sh4::SR_RB|sh4::SR_BL;
        ctx.ssr=sh4::SR_MD|(trial&1);ctx.spc=pc+0x200;
        sys.memory.write16(pc,0x002b);sys.memory.write16(pc+2,0xe005);
    }else{
        ctx.sr=0x700000f0u;ctx.next_event=20+trial;
        sys.memory.write16(pc,0x001b);
        auto id=sys.sched.add("bridge-sleep",[&](uint64_t now,uint64_t){event_cycle=now;});
        sys.sched.request(id,ctx.next_event);
    }
    if(native){
        require(execute_live(api,code,sys)==0,"native control action");
    }else{
        devinterp::Options opts;opts.call_translated=false;opts.max_instructions=steps;
        devinterp::Stats stats;
        require(devinterp::run(ctx,sys.memory,pc+0x100,opts,&stats)==devinterp::Stop::StepLimit,"control oracle");
    }
    if(kind==0){
        require(ctx.pc==pc+2&&sys.traps_taken==1&&ctx.r_bank[0]==trial+103,"TRAPA state");
    }else if(kind==1){
        require(ctx.pc==pc+0x200&&ctx.r[0]==trial+100&&ctx.r_bank[0]==5,"RTE delay slot/banks");
    }else{
        require(ctx.pc==pc+2&&ctx.cycles==20+trial&&event_cycle==20+trial,"SLEEP wakeup");
    }
    return {pack(ctx),sys.memory.tra,sys.memory.expevt,sys.traps_taken,event_cycle};
}
static void test_control_actions(Api& api){
    constexpr uint16_t trap[]={0xc312},rte[]={0x002b,0xe005},sleep[]={0x001b};
    std::array<void*,3> blocks={api.compile(trap,1),api.compile(rte,2),api.compile(sleep,1)};
    for(unsigned kind=0;kind<3;++kind){
        require(blocks[kind],"control block compile");
        for(unsigned trial=0;trial<16;++trial){
            auto a=control_run(api,blocks[kind],false,kind,trial);
            auto b=control_run(api,blocks[kind],true,kind,trial);
            for(unsigned i=0;i<71;++i)require(a.state.regs[i]==b.state.regs[i],"control register mismatch");
            require(a.state.cycles==b.state.cycles&&a.tra==b.tra&&a.expevt==b.expevt&&
                a.traps==b.traps&&a.event_cycle==b.event_cycle,"control result mismatch");
        }
        api.free_code(blocks[kind]);
    }
    constexpr uint16_t ldtlb=0x0038;
    require(api.compile(&ldtlb,1)==nullptr,"unimplemented LDTLB accepted");
    std::cout<<"PASS: 48 TRAPA/RTE/SLEEP comparisons; unsupported LDTLB rejected\n";
}
static Api* irq_api=nullptr;
static const void* irq_code=nullptr;
static System* irq_system=nullptr;
static void native_irq_handler(sh4::Ctx& c,Memory& m){
    require(irq_system&&irq_api&&irq_code&&&c==&irq_system->ctx&&&m==&irq_system->memory,"native handler context");
    require(execute_live(*irq_api,irq_code,*irq_system)==10,"native handler RTE");
}
static void test_native_irq(Api& api){
    constexpr uint16_t first[]={0x7001,0x0009},second[]={0x7002,0x0009};
    constexpr uint16_t handler[]={0x2122,0x002b,0x0009};
    constexpr uint16_t switching[]={0x2122,0x434e,0x002b,0x0009};
    void* a=api.compile(first,2);void* b=api.compile(second,2);
    void* h=api.compile(handler,3);void* sw=api.compile(switching,4);
    require(a&&b&&h&&sw,"native IRQ compile");
    constexpr uint32_t pc=0x8c010000,vbr=0x8c040000,mmio=0x005f7000;
    const sh4::FunctionEntry entry{vbr+0x600,native_irq_handler};
    sh4::register_functions(&entry,1);
    irq_api=&api;
    for(unsigned trial=0;trial<32;++trial){
        const bool switching_task=trial>=16;
        System sys;sys.install();sys.interpret_all=false;
        auto& ctx=sys.ctx;Ack ack(sys);sys.memory.map_mmio(mmio,mmio+4,&ack);
        irq_code=switching_task?sw:h;irq_system=&sys;
        ctx.pc=pc;ctx.vbr=vbr;ctx.r[0]=trial;ctx.r[15]=0x8c0ff000;
        ctx.sr=sh4::SR_MD;ctx.next_event=2;ctx.r_bank[1]=mmio;ctx.r_bank[2]=1;
        ctx.r_bank[3]=pc+0x200;
        auto id=sys.sched.add("native-handler-irq",[&](uint64_t,uint64_t){sys.intc.set_pending(sh4::Irq::Irl9,true);});
        sys.sched.request(id,2);
        require(execute_live(api,a,sys)==0&&ctx.pc==pc+4,"native IRQ first block");
        bool redirected=false;
        try{sys.on_poll(ctx,sys.memory);}catch(const sh4::NonLocalReturn& n){
            require(switching_task&&n.pc==pc+0x200,"unexpected context switch");ctx.pc=n.pc;redirected=true;
        }
        require(sys.interrupts_delivered==1&&ack.count==1&&sys.nesting==0&&sys.frame_pcs.empty(),"native IRQ delivered");
        require(redirected==switching_task&&ctx.pc==(switching_task?pc+0x200:pc+4),"native IRQ resume PC");
        require(ctx.r[0]==trial+1&&ctx.sr==sh4::SR_MD,"native IRQ restored bank");
        require(execute_live(api,b,sys)==0&&ctx.r[0]==trial+3,"native IRQ resumed block");
        irq_system=nullptr;irq_code=nullptr;
    }
    irq_api=nullptr;
    for(void* code:{a,b,h,sw})api.free_code(code);
    std::cout<<"PASS: 32 fully native IRQ handlers, including 16 nonlocal context switches\n";
}

int main(int argc,char** argv){
    try{
#ifdef RAY2DREAM_BRIDGE_STATIC
        require(argc==1,"usage: runtime-bridge-static-test");
        (void)argv;Api api(nullptr);
        std::cout<<"Static Rust backend: no shared bridge library required\n";
#else
        require(argc==2,"usage: runtime-bridge-test <shared-library>");
        Api api(argv[1]);
#endif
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
            require(api.execute(code,&f.state,read_bus,write_bus,cpu_service)==0,"native bus fault");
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
        require(api.execute(code,&f.state,read_bus,write_bus,cpu_service)==1,"callback fault not contained");
        require(f.state.regs[4]==42&&f.state.cycles==1,"execution continued after fault");
        bus.on_device_access={};
        api.free_code(code);
        constexpr uint16_t invalid=0xffff;
        require(api.compile(&invalid,1)==nullptr,"invalid opcode accepted");
        std::cout<<"PASS: "<<count<<" AOT comparisons on DcMemory (RAM aliases, VRAM, ARAM, MMIO); one compiled block reused\n";
        std::cout<<"PASS: MMIO callback exception contained and invalid opcode rejected\n";
        test_store_queue(api);
        test_clock(api);
        test_irq_boundary(api);
        test_fpu_services(api);
        test_reset_fpscr(api);
        test_control_actions(api);
        test_native_irq(api);
        return 0;
    }catch(const std::exception& e){std::cerr<<"runtime bridge: "<<e.what()<<"\n";return 1;}
}
