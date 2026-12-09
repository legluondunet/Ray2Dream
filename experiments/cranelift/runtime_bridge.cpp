// SPDX-License-Identifier: GPL-2.0-only
#include "bridge_runtime.h"
#include "block_plan.h"
#include "boot_probe.h"
#include "multi_plan.h"
#include <string_view>
#include "dream/runtime/hle/bios.h"
#include "dream/runtime/devinterp/interpreter.h"

using namespace dream;
using namespace ray2dream::cranelift;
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

static void test_block_plan(Api& api){
    constexpr uint32_t pc=0x8c010000;
    constexpr uint16_t words[]={0xe103,0xe000,0x7001,0x4110,0x8bfc,
        0xb002,0x0009,0xa003,0x0009,0x7005,0x000b,0x0009};
    constexpr uint32_t end=pc+sizeof(words);
    System sys;
    auto init=[&](System& s){
        s.ctx.pc=pc;s.ctx.next_event=std::numeric_limits<uint64_t>::max();
        for(size_t i=0;i<std::size(words);++i)s.memory.write16(pc+2*i,words[i]);
    };
    init(sys);sys.install();
    BlockPlan plan(api);
    require(!plan.prepare(sys,pc+1,1)&&!plan.prepare(sys,0x005f7000,1)&&
        !plan.prepare(sys,pc,0)&&!plan.prepare(sys,pc,65),"invalid plan ranges");
    for(auto [offset,len]:std::array<std::pair<unsigned,unsigned>,5>{{{0,2},{4,3},{10,2},{14,2},{18,3}}})
        require(plan.prepare(sys,pc+offset,len),"plan compile");
    require(plan.size()==5&&plan.compilations()==5,"plan compilation count");
    require(plan.prepare(sys,pc,2)&&plan.compilations()==5,"plan duplicate compiled");
    const auto first=plan.run(sys,end,1);
    require(first.stop==BlockPlan::Stop::Budget&&first.blocks==1&&sys.ctx.pc==pc+4,"plan budget");
    auto result=plan.run(sys,end,32);
    require(result.stop==BlockPlan::Stop::ReachedEnd&&result.blocks==6&&sys.ctx.r[0]==8,"plan control flow");
    const auto expected=pack(sys.ctx);
    init(sys);sys.ctx.r[0]=0;sys.ctx.r[1]=0;sys.ctx.pr=0;sys.ctx.t=0;sys.ctx.cycles=0;
    devinterp::Options opts;opts.call_translated=false;opts.max_instructions=18;
    devinterp::Stats stats;
    // The reference returns before assigning PC when a branch reaches return_to.
    // Use an unreachable sentinel and stop after exactly the 18 guest instructions.
    auto stop=devinterp::run(sys.ctx,sys.memory,0xffffffffu,opts,&stats);
    require(stop==devinterp::Stop::StepLimit&&stats.instructions==18&&sys.ctx.pc==end,"plan oracle stop");
    auto actual=pack(sys.ctx);
    for(unsigned i=0;i<70;++i)require(actual.regs[i]==expected.regs[i],"plan oracle registers");
    require(actual.cycles==expected.cycles,"plan oracle cycles");
    sys.ctx.pc=pc+2;
    require(plan.run(sys,end,2).stop==BlockPlan::Stop::Missing,"unknown entry accepted");
    sys.ctx.pc=pc;sys.memory.write16(pc,0xe104);
    const auto stale=plan.run(sys,end,32);
    require(stale.stop==BlockPlan::Stop::Changed&&stale.blocks==0&&plan.size()==4,"stale plan executed");
    require(plan.prepare(sys,pc,2)&&plan.compilations()==6,"plan recompile");
    require(plan.run(sys,end,32).stop==BlockPlan::Stop::ReachedEnd&&sys.ctx.r[0]==9,"updated plan");
    require(plan.compilations()==6,"dispatch compiled unexpectedly");
    std::cout<<"PASS: live RAM block plan, branches/calls/returns, instruction signatures, budget and explicit recompile\n";
}

static void test_discovery_bridge(Api& api){
    constexpr uint32_t pc=0x8c010000;
    constexpr uint16_t words[]={0xe103,0xe000,0x7001,0x4110,0x8bfc,
        0xb002,0x0009,0xa003,0x0009,0x7005,0x000b,0x0009};
    constexpr uint32_t end=pc+sizeof(words);
    System sys;sys.install();
    sys.ctx.pc=pc;sys.ctx.next_event=std::numeric_limits<uint64_t>::max();
    for(size_t i=0;i<std::size(words);++i)sys.memory.write16(pc+2*i,words[i]);
    BlockPlan plan(api);
    const auto report=plan.discover_and_prepare(sys,pc,std::size(words),{pc},64);
    require(report.size()==7&&plan.size()==5&&plan.compilations()==5,"discovery bridge count");
    require(report[5].kind==DiscoveryEntry::External&&report[5].pc==end&&
        report[6].kind==DiscoveryEntry::Indirect&&report[6].pc==pc+20,"discovery bridge diagnostics");
    bool rejected=false;
    try{(void)plan.discover_and_prepare(sys,pc,std::size(words),{pc+1},64);}
    catch(const std::runtime_error&){rejected=true;}
    require(rejected&&plan.size()==5&&plan.compilations()==5,"invalid discovery replaced plan");
    auto result=plan.run(sys,end,32);
    require(result.stop==BlockPlan::Stop::ReachedEnd&&result.blocks==7&&sys.ctx.r[0]==8,
        "discovered plan execution");
    require(plan.compilations()==5,"discovered plan compiled during execution");
    std::cout<<"PASS: Rust discovery to C++ RAM plan, transactional preparation and native execution\n";
}

static void test_indirect_discovery(Api& api){
    constexpr uint32_t pc=0x8c010000;
    // JSR @R1; NOP; ADD #2,R0; BRA end; NOP; data; ADD #5,R0; RTS; NOP.
    constexpr uint16_t words[]={0x410b,0x0009,0x7002,0xa004,0x0009,0xffff,0x7005,0x000b,0x0009};
    constexpr uint32_t end=pc+sizeof(words);
    System sys;sys.install();
    for(size_t i=0;i<std::size(words);++i)sys.memory.write16(pc+2*i,words[i]);
    auto init=[&](uint32_t target){
        sys.ctx.pc=pc;sys.ctx.r[0]=0;sys.ctx.r[1]=target;sys.ctx.pr=0;
        sys.ctx.cycles=0;sys.ctx.next_event=std::numeric_limits<uint64_t>::max();
    };
    init(pc+12);
    BlockPlan plan(api);
    plan.discover_and_prepare(sys,pc,std::size(words),{pc},64);
    require(plan.size()==2&&plan.compilations()==2,"initial indirect plan");
    auto limited=plan.run_resolving(sys,end,16,0);
    require(limited.stop==BlockPlan::Stop::DiscoveryLimit&&limited.blocks==1&&
        sys.ctx.pc==pc+12&&sys.ctx.r[0]==0,"indirect discovery limit");
    auto result=plan.run_resolving(sys,end,16,1);
    require(result.stop==BlockPlan::Stop::ReachedEnd&&result.blocks==2&&sys.ctx.r[0]==7,
        "indirect discovery execution");
    require(plan.extensions()==1&&plan.compilations()==3&&plan.size()==3,
        "existing code not reused");
    const auto expected=pack(sys.ctx);
    init(pc+12);
    auto again=plan.run_resolving(sys,end,16,0);
    require(again.stop==BlockPlan::Stop::ReachedEnd&&again.blocks==3&&plan.compilations()==3,
        "indirect target not cached");
    init(pc+12);
    devinterp::Options opts;opts.call_translated=false;opts.max_instructions=8;
    devinterp::Stats stats;
    auto stop=devinterp::run(sys.ctx,sys.memory,0xffffffffu,opts,&stats);
    require(stop==devinterp::Stop::StepLimit&&stats.instructions==8&&sys.ctx.pc==end,
        "indirect oracle stop");
    auto actual=pack(sys.ctx);
    for(unsigned i=0;i<70;++i)require(actual.regs[i]==expected.regs[i],"indirect oracle register");
    require(actual.cycles==expected.cycles,"indirect oracle cycles");
    init(pc+2);
    auto bad=plan.run_resolving(sys,end,16,1);
    require(bad.stop==BlockPlan::Stop::DiscoveryRejected&&bad.blocks==1&&plan.size()==3,
        "indirect delay slot accepted");
    init(0x005f7000);
    require(plan.run_resolving(sys,end,16,1).stop==BlockPlan::Stop::Missing,"out-of-image target accepted");
    init(pc+10);
    require(plan.run_resolving(sys,end,16,1).stop==BlockPlan::Stop::DiscoveryRejected,
        "unsupported indirect target accepted");
    std::cout<<"PASS: indirect RAM targets, bounded incremental discovery, code reuse and rejection guards\n";
}

static void test_bios_dispatch(Api& api){
    constexpr uint32_t pc=0x8c010000;
    constexpr uint16_t words[]={0x410b,0x0009,0x7001,0xa000,0x0009};
    constexpr uint32_t end=pc+sizeof(words);
    System sys;sys.install();hle::Bios bios(sys);bios.install();
    for(size_t i=0;i<std::size(words);++i)sys.memory.write16(pc+2*i,words[i]);
    auto init=[&]{
        sys.ctx.pc=pc;sys.ctx.r[0]=0;sys.ctx.r[1]=sys.memory.read32(hle::Bios::kVecSystem);
        sys.ctx.r[7]=3;sys.ctx.pr=0;sys.ctx.cycles=0;
        sys.ctx.next_event=std::numeric_limits<uint64_t>::max();
    };
    init();
    BlockPlan plan(api);
    plan.discover_and_prepare(sys,pc,std::size(words),{pc},64);
    auto without=plan.run_resolving(sys,end,16,2);
    require(without.stop==BlockPlan::Stop::Missing&&without.blocks==1&&without.services==0&&
        sys.ctx.pc==hle::Bios::kHookSystem&&bios.counts["sysinfo"]==0,"BIOS opt-in guard");
    auto service=plan.run_resolving(sys,end,1,0,&bios);
    require(service.stop==BlockPlan::Stop::Budget&&service.blocks==0&&service.services==1&&
        sys.ctx.pc==pc+4&&sys.ctx.r[0]==hle::Bios::kSysInfoBlock,"BIOS service return/budget");
    auto done=plan.run_resolving(sys,end,16,0,&bios);
    require(done.stop==BlockPlan::Stop::ReachedEnd&&done.blocks==1&&done.services==0&&
        sys.ctx.r[0]==hle::Bios::kSysInfoBlock+1,"BIOS continuation");
    const auto expected=pack(sys.ctx);
    init();
    devinterp::Options opts;opts.call_translated=false;opts.native_lo=hle::Bios::kHookSystem;
    opts.native_hi=hle::Bios::kHookGd2+2;opts.max_instructions=5;
    devinterp::Stats stats;
    auto ref=devinterp::run(sys.ctx,sys.memory,0xffffffffu,opts,&stats);
    require(ref==devinterp::Stop::StepLimit&&stats.instructions==5&&sys.ctx.pc==end,"BIOS oracle stop");
    auto actual=pack(sys.ctx);
    for(unsigned i=0;i<70;++i)require(actual.regs[i]==expected.regs[i],"BIOS oracle register");
    require(actual.cycles==expected.cycles&&bios.counts["sysinfo"]==2,"BIOS cycles/calls");
    init();
    auto again=plan.run_resolving(sys,end,16,0,&bios);
    require(again.stop==BlockPlan::Stop::ReachedEnd&&again.blocks==2&&again.services==1&&
        plan.compilations()==2,"BIOS service accounting");
    std::cout<<"PASS: explicit BIOS HLE dispatch, guest PR, service budget and interpreter comparison\n";
}

static void test_discovered_irq(Api& api){
    constexpr uint32_t pc=0x8c010000,handler=pc+0x40,alternate=pc+0x20,end=pc+0x200,mmio=0x005f7000;
    for(unsigned trial=0;trial<8;++trial){
        const bool switching=trial>=4;
        System sys;sys.install();Ack ack(sys);sys.memory.map_mmio(mmio,mmio+4,&ack);
        for(unsigned offset=0;offset<0x50;offset+=2)sys.memory.write16(pc+offset,0xffff);
        // ADD #1; BF to second block; NOP; ADD #2; BRA end; NOP.
        const uint16_t main_words[]={0x7001,0x8b00,0x0009,0x7002,0xa0fa,0x0009};
        for(size_t i=0;i<std::size(main_words);++i)sys.memory.write16(pc+2*i,main_words[i]);
        sys.memory.write16(alternate,0x7009);sys.memory.write16(alternate+2,0xa0ed);
        sys.memory.write16(alternate+4,0x0009);
        sys.memory.write16(handler,0x2122);
        unsigned rte_offset=2;
        if(switching){sys.memory.write16(handler+2,0x434e);rte_offset=4;}
        sys.memory.write16(handler+rte_offset,0x002b);
        sys.memory.write16(handler+rte_offset+2,0x0009);
        auto& c=sys.ctx;c.pc=pc;c.vbr=handler-0x600;c.r[0]=trial;
        c.r[15]=0x8c0ff000;c.r_bank[1]=mmio;c.r_bank[2]=1;c.r_bank[3]=alternate;
        c.sr=sh4::SR_MD;c.next_event=3;
        auto id=sys.sched.add("discovered-native-irq",[&](uint64_t,uint64_t){
            sys.intc.set_pending(sh4::Irq::Irl9,true);
        });
        sys.sched.request(id,3);
        BlockPlan plan(api);
        plan.discover_and_prepare(sys,pc,0x50/2,{pc},128);
        require(plan.size()==3,"IRQ initial main plan");
        unsigned handler_calls=0;
        sys.native_exception_handler=[&](sh4::Ctx& state,Memory& memory){
            require(&state==&sys.ctx&&&memory==&sys.memory&&state.pc==handler,"IRQ callback context");
            ++handler_calls;
            plan.run_exception(sys,16,2);
        };
        bool redirected=false;
        try{
            auto r=plan.run_resolving(sys,end,16,2);
            require(!switching&&r.stop==BlockPlan::Stop::ReachedEnd,"native IRQ main completion");
        }catch(const sh4::NonLocalReturn& n){
            require(switching&&n.pc==alternate,"native IRQ nonlocal destination");
            redirected=true;c.pc=n.pc;
            auto r=plan.run_resolving(sys,end,16,2);
            require(r.stop==BlockPlan::Stop::ReachedEnd,"native IRQ alternate completion");
        }
        require(redirected==switching&&handler_calls==1&&ack.count==1&&
            sys.interrupts_delivered==1&&sys.nesting==0&&sys.frame_pcs.empty(),"IRQ frame bookkeeping");
        require(c.pc==end&&c.r[0]==trial+(switching?10:3)&&c.sr==sh4::SR_MD,
            "discovered IRQ resume state");
        require(plan.extensions()==(switching?2u:1u),"IRQ discovery count");
        sys.native_exception_handler={};
    }
    std::cout<<"PASS: dynamically discovered native IRQ handlers, RTE and nonlocal task-switch resume\n";
}

static void test_boot_image(Api& api){
    constexpr uint32_t pc=0x8c010000;
    constexpr uint16_t words[]={0xe003,0x7002,0x000b,0x0009};
    std::array<char,sizeof(words)> bytes{};
    for(size_t i=0;i<std::size(words);++i){
        bytes[2*i]=char(words[i]&0xff);bytes[2*i+1]=char(words[i]>>8);
    }
    System sys;sys.install();hle::Bios bios(sys);
    for(auto [base,entry]:std::array<std::pair<uint32_t,uint32_t>,4>{{
        {0x8c000000,0x8c000000},{pc+1,pc+2},{pc,pc+8},{0x8cfffffc,0x8cfffffc}}}){
        bool rejected=false;
        try{(void)load_boot_image(sys,bios,bytes,base,entry);}
        catch(const std::runtime_error&){rejected=true;}
        require(rejected,"invalid boot image accepted");
    }
    const auto image=load_boot_image(sys,bios,bytes,pc,pc);
    require(image.base==pc&&image.entry==pc&&image.words==4&&sys.ctx.pc==pc&&
        sys.ctx.pr==0xac00043c&&sys.ctx.fpscr==0x00040001,"Katana boot context");
    for(size_t i=0;i<std::size(words);++i)
        require(sys.memory.read16(pc+2*i)==words[i],"boot image bytes");
    BlockPlan plan(api);
    plan.discover_and_prepare(sys,image.base,image.words,{image.entry},32);
    const auto result=plan.run_resolving(sys,sys.ctx.pr,8,2,&bios);
    require(result.stop==BlockPlan::Stop::ReachedEnd&&result.blocks==1&&
        sys.ctx.r[0]==5&&plan.compilations()==1,"native boot program");
    std::cout<<"PASS: synthetic boot image, Katana initial state and native entry/return without external compiler\n";
}

static void test_relocated_code(Api& api){
    constexpr uint32_t pc=0x8c010000,reloc=0x8c000600;
    // Guest writes an initially absent RAM routine then calls it indirectly.
    constexpr uint16_t words[]={0x2122,0x2452,0x410b,0x0009,0x7002,0xa000,0x0009};
    constexpr uint32_t end=pc+sizeof(words);
    System sys;sys.install();
    for(size_t i=0;i<std::size(words);++i)sys.memory.write16(pc+2*i,words[i]);
    auto init=[&]{
        sys.ctx.pc=pc;sys.ctx.pr=0;sys.ctx.r[0]=0;
        sys.ctx.r[1]=reloc;sys.ctx.r[2]=0x000b7005;
        sys.ctx.r[4]=reloc+4;sys.ctx.r[5]=0x00090009;
        sys.ctx.cycles=0;sys.ctx.next_event=std::numeric_limits<uint64_t>::max();
        sys.memory.write32(reloc,0xffffffff);sys.memory.write32(reloc+4,0xffffffff);
    };
    init();
    MultiPlan plan(api);
    plan.add_range(pc,std::size(words),64);
    plan.add_range(reloc,4,16);
    bool rejected=false;
    try{plan.add_range(pc+2,2,16);}catch(const std::runtime_error&){rejected=true;}
    require(rejected,"overlapping range accepted");
    plan.prepare(sys,pc,{pc});
    require(plan.compilations()==2,"relocation compiled before copy");
    auto limited=plan.run(sys,end,16,0);
    require(limited.stop==MultiPlan::Stop::DiscoveryLimit&&limited.blocks==1&&
        sys.ctx.pc==reloc&&sys.memory.read32(reloc)==0x000b7005,"relocation discovery budget");
    auto done=plan.run(sys,end,16,1);
    require(done.stop==MultiPlan::Stop::ReachedEnd&&done.blocks==2&&done.discoveries==1&&
        sys.ctx.r[0]==7&&plan.compilations()==3,"relocated native routine");
    const auto expected=pack(sys.ctx);
    init();
    auto again=plan.run(sys,end,16,0);
    require(again.stop==MultiPlan::Stop::ReachedEnd&&again.blocks==3&&
        again.discoveries==0&&plan.compilations()==3,"relocated routine reuse");
    init();
    devinterp::Options opts;opts.call_translated=false;opts.max_instructions=10;
    devinterp::Stats stats;
    auto ref=devinterp::run(sys.ctx,sys.memory,0xffffffffu,opts,&stats);
    require(ref==devinterp::Stop::StepLimit&&stats.instructions==10&&sys.ctx.pc==end,
        "relocated oracle stop");
    auto actual=pack(sys.ctx);
    for(unsigned i=0;i<70;++i)require(actual.regs[i]==expected.regs[i],"relocated oracle registers");
    require(actual.cycles==expected.cycles,"relocated oracle cycles");
    sys.ctx.pc=reloc;sys.memory.write16(reloc,0x7006);
    require(plan.run(sys,end,16,1).stop==MultiPlan::Stop::Changed,"changed relocation retried");
    std::cout<<"PASS: guest-written relocated code, multi-range dispatch, shared budget and native code reuse\n";
}

static void test_relocated_irq(Api& api){
    constexpr uint32_t pc=0x8c010000,handler=0x8c000600,alternate=pc+0x20,end=pc+0x200,mmio=0x005f7000;
    for(unsigned trial=0;trial<8;++trial){
        const bool switching=trial>=4;
        System sys;sys.install();Ack ack(sys);sys.memory.map_mmio(mmio,mmio+4,&ack);
        for(unsigned offset=0;offset<0x40;offset+=2)sys.memory.write16(pc+offset,0xffff);
        const uint16_t main_words[]={0x7001,0x8b00,0x0009,0x7002,0xa0fa,0x0009};
        for(size_t i=0;i<std::size(main_words);++i)sys.memory.write16(pc+2*i,main_words[i]);
        sys.memory.write16(alternate,0x7009);sys.memory.write16(alternate+2,0xa0ed);
        sys.memory.write16(alternate+4,0x0009);
        sys.memory.write16(handler,0x2122);
        unsigned rte_offset=2;
        if(switching){sys.memory.write16(handler+2,0x434e);rte_offset=4;}
        sys.memory.write16(handler+rte_offset,0x002b);
        sys.memory.write16(handler+rte_offset+2,0x0009);
        auto& c=sys.ctx;c.pc=pc;c.vbr=0x8c000000;c.r[0]=trial;
        c.r[15]=0x8c0ff000;c.r_bank[1]=mmio;c.r_bank[2]=1;c.r_bank[3]=alternate;
        c.sr=sh4::SR_MD;c.next_event=3;
        auto id=sys.sched.add("relocated-native-irq",[&](uint64_t,uint64_t){
            sys.intc.set_pending(sh4::Irq::Irl9,true);
        });
        sys.sched.request(id,3);
        MultiPlan plan(api);
        plan.add_range(pc,0x40/2,128);plan.add_range(handler,8,16);
        plan.prepare(sys,pc,{pc});
        require(plan.compilations()==3,"IRQ relocation compiled too early");
        unsigned handler_calls=0;
        sys.native_exception_handler=[&](sh4::Ctx& state,Memory& memory){
            require(&state==&sys.ctx&&&memory==&sys.memory&&state.pc==handler,"relocated IRQ callback context");
            ++handler_calls;
            plan.run_exception(sys,16,2);
        };
        bool redirected=false;
        try{
            auto r=plan.run(sys,end,16,2);
            require(!switching&&r.stop==MultiPlan::Stop::ReachedEnd,"relocated IRQ main completion");
        }catch(const sh4::NonLocalReturn& n){
            require(switching&&n.pc==alternate,"relocated IRQ nonlocal destination");
            redirected=true;c.pc=n.pc;
            auto r=plan.run(sys,end,16,2);
            require(r.stop==MultiPlan::Stop::ReachedEnd,"relocated IRQ alternate completion");
        }
        require(redirected==switching&&handler_calls==1&&ack.count==1&&
            sys.interrupts_delivered==1&&sys.nesting==0&&sys.frame_pcs.empty(),"relocated IRQ frame");
        require(c.pc==end&&c.r[0]==trial+(switching?10:3)&&c.sr==sh4::SR_MD,
            "relocated IRQ resume state");
        require(plan.compilations()==(switching?5u:4u),"relocated IRQ compilation count");
        sys.native_exception_handler={};
    }
    std::cout<<"PASS: native IRQ in separate vector RAM range, RTE and task-switch resume\n";
}

static void test_long_lazy_irq(Api& api){
    constexpr uint32_t pc=0x8c010000,handler=0x8c000600,end=pc+0x200,
        mmio=0x005f7000,dest=0x8c020000;
    constexpr unsigned stores=160;
    System sys;sys.install();sys.native_only=true;hle::Bios bios(sys);
    Ack ack(sys);sys.memory.map_mmio(mmio,mmio+4,&ack);
    sys.memory.write16(pc,0xe007);sys.memory.write16(pc+2,0x000b);
    sys.memory.write16(pc+4,0x0009);
    uint32_t at=handler;
    auto emit=[&](uint16_t w){sys.memory.write16(at,w);at+=2;};
    emit(0x2122); // acknowledge the pending interrupt
    for(unsigned i=0;i<stores;++i){
        emit(0x2322); // MOV.L R2,@R3 -- each store ends a lazy block
        emit(0x7304); // ADD #4,R3
    }
    emit(0x002b);emit(0x0009); // RTE, NOP
    auto& c=sys.ctx;c.pc=pc;c.pr=end;c.vbr=0x8c000000;
    c.sr=sh4::SR_MD;c.r[15]=0x8c0ff000;
    c.r_bank[1]=mmio;c.r_bank[2]=0x12345678;c.r_bank[3]=dest;
    c.next_event=0;
    sys.intc.set_pending(sh4::Irq::Irl9,true);
    MultiPlan plan(api,true);
    plan.add_range(pc,3,3);plan.add_range(handler,(at-handler)/2,(at-handler)/2);
    auto result=run_boot_probe(plan,sys,bios,end,8,2);
    require(!result.redirected&&result.dispatch.stop==MultiPlan::Stop::ReachedEnd&&
        c.pc==end&&c.r[0]==7&&ack.count==1&&sys.interrupts_delivered==1&&
        sys.nesting==0&&sys.frame_pcs.empty()&&!sys.native_exception_handler,
        "long lazy IRQ must complete RTE and resume");
    require(plan.compilations()>128&&sys.interpreter_runs==0&&sys.memory.faults().total()==0,
        "long lazy IRQ discovery or native execution");
    for(unsigned i=0;i<stores;++i)
        require(sys.memory.read32(dest+4*i)==0x12345678,"long IRQ store missing");
    require(sys.memory.read32(dest+4*stores)==0,"long IRQ writes beyond fixture");
    std::cout<<"PASS: long lazy IRQ exceeds old 16-discovery/128-block limits, resumes exactly once\n";
}

static void test_irq_execution_budget(Api& api){
    constexpr uint32_t pc=0x8c010000,handler=0x8c000600,end=pc+0x200,mmio=0x005f7000;
    constexpr uint32_t iterations=100000;
    // Acknowledge, count down using a real SH-4 conditional loop, then RTE.
    constexpr uint16_t words[]={0x2132,0x4210,0x8bfd,0x002b,0x0009};
    for(bool short_budget:{true,false}){
        System sys;sys.install();sys.native_only=true;hle::Bios bios(sys);
        Ack ack(sys);sys.memory.map_mmio(mmio,mmio+4,&ack);
        sys.memory.write16(pc,0xe007);sys.memory.write16(pc+2,0x000b);sys.memory.write16(pc+4,0x0009);
        for(size_t i=0;i<std::size(words);++i)sys.memory.write16(handler+2*i,words[i]);
        auto& c=sys.ctx;c.pc=pc;c.pr=end;c.vbr=0x8c000000;c.sr=sh4::SR_MD;c.r[15]=0x8c0ff000;
        c.r_bank[1]=mmio;c.r_bank[2]=iterations;c.r_bank[3]=1;c.next_event=0;
        sys.intc.set_pending(sh4::Irq::Irl9,true);
        MultiPlan plan(api,true);plan.add_range(pc,3,3);plan.add_range(handler,std::size(words),std::size(words));
        if(short_budget){
            sys.native_exception_handler=[&](sh4::Ctx&,Memory&){plan.run_exception(sys,65536,4096,&bios);};
            bool limited=false;
            try{(void)plan.run(sys,end,8,2,&bios);}
            catch(const std::runtime_error& e){
                const std::string message=e.what();
                limited=message.find("stop budget (1)")!=std::string::npos&&message.find("elapsed_cycles=")!=std::string::npos;
            }
            require(limited&&plan.exception_stats().started==1&&plan.exception_stats().returned==0,
                "old IRQ work budget must stop and report context");
        }else{
            const auto result=run_boot_probe(plan,sys,bios,end,8,2);
            const auto& stats=plan.exception_stats();
            require(!result.redirected&&result.dispatch.stop==MultiPlan::Stop::ReachedEnd&&c.pc==end&&c.r[0]==7,
                "long IRQ loop must resume main program");
            require(stats.started==1&&stats.returned==1&&stats.max_work>65536&&
                stats.max_work_entry==handler&&stats.max_cycles>=iterations&&c.r_bank[2]==0,
                "long IRQ loop accounting or countdown");
        }
        require(ack.count==1&&sys.interrupts_delivered==1&&sys.nesting==0&&
            sys.frame_pcs.empty()&&sys.interpreter_runs==0&&sys.memory.faults().total()==0,
            "IRQ frame, acknowledgement or execution mismatch");
        sys.native_exception_handler={};
    }
    std::cout<<"PASS: IRQ work limit is explicit; 100000-iteration IRQ resumes without legacy fallback\n";
}

static void test_native_profile(Api& api){
    constexpr uint32_t pc=0x8c010000,dest=0x8c020000;
    // Store then branch back; equal workloads with and without profiling.
    constexpr uint16_t words[]={0x2122,0xaffd,0x0009};
    constexpr size_t budget=NativeProfile::interval*3;
    uint64_t cycles=0;
    for(bool enabled:{false,true}){
        api.profile_enabled=enabled;api.profile={};
        System sys;sys.install();sys.native_only=true;
        for(size_t i=0;i<std::size(words);++i)sys.memory.write16(pc+2*i,words[i]);
        sys.ctx.pc=pc;sys.ctx.r[1]=dest;sys.ctx.r[2]=0x12345678;
        sys.ctx.next_event=std::numeric_limits<uint64_t>::max();
        BlockPlan plan(api);plan.configure_lazy(pc,std::size(words));
        const auto r=plan.run_resolving(sys,0xffffffffu,budget,8);
        require(r.stop==BlockPlan::Stop::Budget&&r.blocks==budget&&
            sys.memory.read32(dest)==0x12345678&&sys.memory.faults().total()==0,
            "profile fixture execution");
        if(!enabled){
            cycles=sys.ctx.cycles;
            require(api.profile.attempts==0&&api.profile.samples==0&&api.profile.compile_calls==0,
                "disabled profile recorded timings");
        }else{
            require(sys.ctx.cycles==cycles&&api.profile.samples>=2&&
                api.profile.totals.bus_calls>0&&api.profile.compile_calls>0,
                "sampled timings missing or changed execution");
        }
    }
    api.profile_enabled=false;api.profile={};
    std::cout<<"PASS: opt-in native timing samples, identical guest cycles and RAM with profiling disabled/enabled\n";
}

static void test_lookup_cache(Api& api){
    constexpr uint32_t a=0x8c010000,b=a+8192,end=0x8c030000;
    // Distinct entries collide in the direct-mapped index. Every call must
    // select the correct PC, including after a stale block is rebuilt.
    for(bool enabled:{false,true}){
        api.lookup_cache_enabled=enabled;api.profile_enabled=true;api.profile={};
        api.lookup_cache_hits=api.lookup_cache_misses=0;
        System sys;sys.install();sys.native_only=true;
        for(auto pc:{a,b}){
            sys.memory.write16(pc,pc==a?0xe003:0xe007);
            sys.memory.write16(pc+2,0x000b);sys.memory.write16(pc+4,0x0009);
        }
        BlockPlan plan(api);plan.configure_lazy(a,(b-a)/2+3);
        auto call=[&](uint32_t pc,uint32_t expected){
            sys.ctx.pc=pc;sys.ctx.pr=end;sys.ctx.next_event=std::numeric_limits<uint64_t>::max();
            const auto r=plan.run_resolving(sys,end,8,2);
            require(r.stop==BlockPlan::Stop::ReachedEnd&&r.blocks==1&&sys.ctx.r[0]==expected,
                "lookup cache returned wrong or stale block");
        };
        call(a,3);call(a,3);call(b,7);call(b,7);call(a,3);
        sys.memory.write16(a,0xe005);call(a,5);call(a,5);call(b,7);
        require(plan.compilations()==3&&sys.memory.faults().total()==0,
            "lookup cache stale invalidation");
        require(enabled?(api.lookup_cache_hits>0&&api.lookup_cache_misses>0):
            (api.lookup_cache_hits==0&&api.lookup_cache_misses==0),"lookup cache counters");
    }
    api.lookup_cache_enabled=true;api.profile_enabled=false;api.profile={};
    api.lookup_cache_hits=api.lookup_cache_misses=0;
    // Static plan replacement must also invalidate every cached node pointer.
    System sys;sys.install();
    sys.memory.write16(a,0xe003);sys.memory.write16(a+2,0x000b);sys.memory.write16(a+4,0x0009);
    BlockPlan plan(api);
    auto run=[&](uint32_t expected){
        sys.ctx.pc=a;sys.ctx.pr=end;sys.ctx.next_event=std::numeric_limits<uint64_t>::max();
        require(plan.run(sys,end,4).stop==BlockPlan::Stop::ReachedEnd&&sys.ctx.r[0]==expected,
            "lookup cache after static replacement");
    };
    plan.discover_and_prepare(sys,a,3,{a},8);run(3);
    sys.memory.write16(a,0xe005);
    plan.discover_and_prepare(sys,a,3,{a},8);run(5);
    std::cout<<"PASS: native lookup cache hits, collisions, stale RAM and static replacement; reference mode equivalent\n";
}

static void test_boot_metadata(Api& api){
    constexpr uint32_t base=0x8c010000,link=0x0c010000,reloc=0x8c000600;
    // Main entry returns; extra seed reaches a separate routine. The relocation
    // source contains code but is not eagerly copied into the destination.
    constexpr uint16_t words[]={0xe003,0x000b,0x0009,0xffff,0x7005,0x000b,0x0009};
    std::array<char,sizeof(words)> bytes{};
    for(size_t i=0;i<std::size(words);++i){
        bytes[2*i]=char(words[i]&0xff);bytes[2*i+1]=char(words[i]>>8);
    }
    System sys;sys.install();hle::Bios bios(sys);
    auto image=load_boot_image(sys,bios,bytes,base,base);
    dream::translator::GameConfig cfg;
    cfg.load_address=cfg.entry=base;cfg.link_address=link;
    cfg.extra_functions={link+8,link+8};
    cfg.relocations={{link+8,6,reloc,{reloc}}};
    const auto config=boot_plan_config(cfg,image);
    require(config.seeds==std::vector<uint32_t>{base,base+8}&&
        config.relocations.size()==1&&config.relocations[0].base==reloc&&
        config.relocations[0].words==3,"edition metadata mapping");
    MultiPlan plan(api);
    const auto original_ram=sys.memory.read32(reloc);
    prepare_boot_plan(plan,sys,image,config);
    require(plan.compilations()==2&&sys.memory.read32(reloc)==original_ram,
        "relocation copied or compiled prematurely");
    auto result=run_boot_probe(plan,sys,bios,sys.ctx.pr,8,2);
    require(!result.redirected&&result.dispatch.stop==MultiPlan::Stop::ReachedEnd&&
        sys.ctx.r[0]==3&&!sys.native_exception_handler,"boot metadata entry/handler lifetime");
    for(unsigned kind=0;kind<6;++kind){
        auto bad=cfg;
        switch(kind){
        case 0:bad.extra_functions={link+sizeof(words)};break;
        case 1:bad.relocations[0].source=link+sizeof(words);break;
        case 2:bad.relocations[0].dest=base;break;
        case 3:bad.relocations[0].entries={reloc+6};break;
        case 4:bad.relocations.push_back(bad.relocations[0]);break;
        case 5:bad.relocations[0].dest=hle::Bios::kHookSystem;
               bad.relocations[0].entries={hle::Bios::kHookSystem};break;
        }
        bool rejected=false;
        try{(void)boot_plan_config(bad,image);}catch(const std::runtime_error&){rejected=true;}
        require(rejected,"invalid edition metadata accepted");
    }
    std::cout<<"PASS: edition link/load seed mapping, deferred relocation regions and metadata guards\n";
}

static void test_deferred_device_stop(Api& api){
    struct StopMarker{unsigned reason;};
    constexpr uint32_t pc=0x8c010000,mmio=0x005f7000;
    for(bool write:{false,true}){
        const uint16_t words[]={uint16_t(write?0x2122:0x6312),0xe405};
        std::unique_ptr<void,void(*)(void*)> code(api.compile(words,2),api.free_code);
        require(bool(code),"deferred callback block compilation");
        System sys;sys.install();Device dev;sys.memory.map_mmio(mmio,mmio+4,&dev);
        auto& c=sys.ctx;c.pc=pc;c.r[1]=mmio;c.r[2]=17;c.r[4]=42;
        c.next_event=std::numeric_limits<uint64_t>::max();
        auto id=sys.sched.add("deferred-device-stop",[&](uint64_t,uint64_t){
            require(sys.advancing_for_device,"scheduler not inside device guard");
            throw StopMarker{write?2u:1u};
        });
        sys.sched.request(id,1);
        bool stopped=false;
        try{(void)execute_live(api,code.get(),sys);}
        catch(const StopMarker& s){stopped=s.reason==(write?2u:1u);}
        require(stopped&&!sys.advancing_for_device&&c.cycles==1&&c.pc==pc&&c.r[4]==42,
            "typed stop lost, guard leaked or block continued");
        require(dev.reads==0&&dev.writes==0,"device operated after deferred stop");
    }
    std::cout<<"PASS: typed device/scheduler stop deferred until C++ boundary; native block halted and guard restored\n";
}

static void test_native_only_guard(){
    System sys;sys.install();sys.native_only=true;
    for(bool resume:{false,true}){
        bool stopped=false;
        try{
            if(resume)sys.on_resume(sys.ctx,sys.memory,0x8c010000);
            else sys.on_untranslated(sys.ctx,sys.memory,0x8c010000);
        }catch(const UntranslatedCall&){stopped=true;}
        require(stopped,"unexpected interpreter fallback in native-only mode");
    }
    require(sys.interpreter_runs==0&&sys.interpreted_instructions==0,"native-only interpreter counters");
    std::cout<<"PASS: native-only runtime rejects unexpected legacy calls and resumes\n";
}

static void test_dispatch_aliases(Api& api){
    constexpr uint32_t pc=0x8c010000,reloc=0x8c000600;
    constexpr uint16_t words[]={0x410b,0x0009,0x7002,0xa000,0x0009};
    constexpr uint16_t routine[]={0x7005,0x000b,0x0009};
    System sys;sys.install();hle::Bios bios(sys);bios.install();
    for(size_t i=0;i<std::size(words);++i)sys.memory.write16(pc+2*i,words[i]);
    for(size_t i=0;i<std::size(routine);++i)sys.memory.write16(reloc+2*i,routine[i]);
    MultiPlan plan(api);
    plan.add_range(pc,std::size(words),32);plan.add_range(reloc,std::size(routine),16);
    plan.prepare(sys,pc,{pc});
    const std::array<uint32_t,3> segments={0,0x80000000u,0xa0000000u};
    for(auto caller:segments)for(auto callee:segments){
        auto init=[&]{
            auto& c=sys.ctx;c.pc=(pc&0x1fffffffu)|caller;c.pr=0;c.r[0]=0;
            c.r[1]=(reloc&0x1fffffffu)|callee;c.cycles=0;
            c.next_event=std::numeric_limits<uint64_t>::max();
        };
        init();
        const uint32_t end=sys.ctx.pc+sizeof(words);
        auto result=plan.run(sys,end,16,2,&bios);
        require(result.stop==MultiPlan::Stop::ReachedEnd&&result.blocks==3&&sys.ctx.r[0]==7&&
            sys.ctx.pc==end&&sys.ctx.pr==end-6,"guest alias PC/PR");
        const auto expected=pack(sys.ctx);
        init();
        devinterp::Options opts;opts.call_translated=false;opts.max_instructions=8;
        devinterp::Stats stats;
        auto ref=devinterp::run(sys.ctx,sys.memory,0xffffffffu,opts,&stats);
        require(ref==devinterp::Stop::StepLimit&&stats.instructions==8&&sys.ctx.pc==end,"alias oracle stop");
        const auto actual=pack(sys.ctx);
        for(unsigned i=0;i<70;++i)require(actual.regs[i]==expected.regs[i],"alias oracle register");
        require(actual.cycles==expected.cycles,"alias oracle cycles");
    }
    require(plan.compilations()==3,"RAM aliases recompiled");
    for(auto segment:segments){
        sys.ctx.pc=pc;sys.ctx.r[1]=(hle::Bios::kHookSystem&0x1fffffffu)|segment;
        sys.ctx.r[7]=3;sys.ctx.cycles=0;
        sys.ctx.next_event=std::numeric_limits<uint64_t>::max();
        auto r=plan.run(sys,pc+sizeof(words),16,2,&bios);
        require(r.stop==MultiPlan::Stop::ReachedEnd&&r.services==1&&
            sys.ctx.r[0]==hle::Bios::kSysInfoBlock+2,"aliased BIOS service");
    }
    sys.ctx.pc=0xec010000;
    require(plan.run(sys,pc+sizeof(words),16,2,&bios).stop==MultiPlan::Stop::Missing,
        "P4 address incorrectly aliased");
    std::cout<<"PASS: nine guest RAM alias pairs, three BIOS aliases, native code reuse and preserved architectural PC/PR\n";
}

static void test_code_pool(Api& api){
    constexpr uint32_t a=0x8c010000,b=a+0x20,end=a+0x100;
    constexpr uint16_t words[]={0xd001,0x000b,0x0009};
    System sys;sys.install();
    for(auto pc:{a,b})for(size_t i=0;i<std::size(words);++i)
        sys.memory.write16(pc+2*i,words[i]);
    sys.memory.write32(a+8,0x12345678);sys.memory.write32(b+8,0xabcdef01);
    const auto generated=api.pool_compilations(),hits=api.pool_hits();
    {
        BlockPlan first(api),second(api);
        require(first.prepare(sys,a,3)&&second.prepare(sys,b,3),"shared code preparation");
        require(api.pool_compilations()==generated+1&&api.pool_hits()==hits+1,
            "identical instruction sequences did not share code");
        for(auto pc:{a,b}){
            sys.ctx.pc=pc;sys.ctx.pr=end;sys.ctx.cycles=0;
            sys.ctx.next_event=std::numeric_limits<uint64_t>::max();
            auto& plan=pc==a?first:second;
            auto r=plan.run(sys,end,2);
            require(r.stop==BlockPlan::Stop::ReachedEnd&&r.blocks==1&&
                sys.ctx.r[0]==(pc==a?0x12345678u:0xabcdef01u),"shared PC-relative execution");
        }
        sys.ctx.pc=a;sys.memory.write16(a,0xe003);
        require(first.run(sys,end,2).stop==BlockPlan::Stop::Changed,"stale shared code accepted");
        sys.ctx.pc=b;sys.ctx.pr=end;
        require(second.run(sys,end,2).stop==BlockPlan::Stop::ReachedEnd&&
            sys.ctx.r[0]==0xabcdef01u,"invalidation damaged independent plan");
    }
    BlockPlan fresh(api);
    require(fresh.prepare(sys,b,3)&&api.pool_compilations()==generated+2,
        "expired weak code handle not reclaimed");
    std::cout<<"PASS: shared native code across distinct PCs, relative loads, independent invalidation and weak lifetime\n";
}

static void test_lazy_dispatch(Api& api){
    constexpr uint32_t pc=0x8c010000,end=pc+0x100;
    constexpr uint16_t words[]={0x2121,0xe001,0x000b,0x0009};
    System sys;sys.install();
    for(size_t i=0;i<std::size(words);++i)sys.memory.write16(pc+2*i,words[i]);
    auto init=[&]{
        sys.ctx.pc=pc;sys.ctx.pr=end;sys.ctx.r[0]=0;
        sys.ctx.r[1]=pc+2;sys.ctx.r[2]=0xe007;sys.ctx.cycles=0;
        sys.ctx.next_event=std::numeric_limits<uint64_t>::max();
    };
    init();
    MultiPlan plan(api,true);
    plan.add_range(pc,std::size(words),16);
    require(plan.compilations()==0,"lazy plan compiled eagerly");
    auto first=plan.run(sys,end,1,1);
    require(first.stop==MultiPlan::Stop::Budget&&first.blocks==1&&first.discoveries==1&&
        sys.ctx.pc==pc+2&&sys.memory.read16(pc+2)==0xe007,"lazy store boundary");
    auto done=plan.run(sys,end,8,1);
    require(done.stop==MultiPlan::Stop::ReachedEnd&&done.blocks==1&&done.discoveries==1&&
        sys.ctx.r[0]==7&&plan.compilations()==2,"lazy modified instruction execution");
    const auto expected=pack(sys.ctx);
    init();
    auto again=plan.run(sys,end,8,0);
    require(again.stop==MultiPlan::Stop::ReachedEnd&&again.blocks==2&&again.discoveries==0,
        "lazy code reuse");
    sys.memory.write16(pc+2,0xe001);init();
    devinterp::Options opts;opts.call_translated=false;opts.max_instructions=4;
    devinterp::Stats stats;
    auto ref=devinterp::run(sys.ctx,sys.memory,0xffffffffu,opts,&stats);
    require(ref==devinterp::Stop::StepLimit&&stats.instructions==4&&sys.ctx.pc==end,
        "lazy oracle stop");
    auto actual=pack(sys.ctx);
    for(unsigned i=0;i<70;++i)require(actual.regs[i]==expected.regs[i],"lazy oracle register");
    require(actual.cycles==expected.cycles,"lazy oracle cycles");
    sys.ctx.pc=pc+6;
    auto bad=plan.run(sys,end,8,1);
    require(bad.stop==MultiPlan::Stop::DiscoveryRejected&&bad.blocks==0,
        "lazy delay slot accepted as new entry");
    require(plan.compilations()==2,"lazy invalid entry compiled");
    std::cout<<"PASS: lazy native dispatch, self-modifying next instruction, bounded discovery and delay-slot guard\n";
}

static void test_lazy_overlay(Api& api){
    constexpr uint32_t pc=0x8c010000,end=pc+0x100;
    System sys;sys.install();
    auto init=[&](uint32_t entry){
        sys.ctx.pc=entry;sys.ctx.pr=end;sys.ctx.r[0]=0;sys.ctx.cycles=0;
        sys.ctx.next_event=std::numeric_limits<uint64_t>::max();
    };
    sys.memory.write16(pc,0xe003);sys.memory.write16(pc+2,0x000b);
    sys.memory.write16(pc+4,0x0009);sys.memory.write16(pc+6,0x000b);
    sys.memory.write16(pc+8,0x0009);
    BlockPlan plan(api);plan.configure_lazy(pc,5);
    init(pc);
    auto first=plan.run_resolving(sys,end,8,2);
    require(first.stop==BlockPlan::Stop::ReachedEnd&&sys.ctx.r[0]==3&&plan.compilations()==1,
        "initial lazy overlay");
    init(pc);sys.memory.write16(pc,0xe005);
    auto limited=plan.run_resolving(sys,end,8,0);
    require(limited.stop==BlockPlan::Stop::DiscoveryLimit&&limited.blocks==0&&
        sys.ctx.pc==pc&&sys.ctx.cycles==0,"stale lazy code ran before rebuild");
    auto next=plan.run_resolving(sys,end,8,1);
    require(next.stop==BlockPlan::Stop::ReachedEnd&&next.blocks==1&&
        sys.ctx.r[0]==5&&plan.compilations()==2,"lazy overlay rebuild");
    init(pc+4);
    require(plan.run_resolving(sys,end,8,1).stop==BlockPlan::Stop::DiscoveryRejected,
        "unchanged delay slot accepted");
    // The branch is overwritten: the old slot is now an ordinary reachable
    // instruction. Revalidate its former owner before considering the target.
    sys.memory.write16(pc+2,0x0009);sys.memory.write16(pc+4,0xe007);
    init(pc+4);
    auto changed=plan.run_resolving(sys,end,8,1);
    require(changed.stop==BlockPlan::Stop::ReachedEnd&&sys.ctx.r[0]==7&&
        plan.compilations()==3,"obsolete delay ownership blocked overlay");
    std::cout<<"PASS: lazy overlay invalidation before execution, bounded rebuild and stale delay ownership\n";
}

int main(int argc,char** argv){
    try{
#ifdef RAY2DREAM_BRIDGE_STATIC
        Api api(nullptr);
        if(argc==3&&std::string_view(argv[1])=="--inspect-chd")
            return inspect_original(api,argv[2]);
        if(argc==3&&std::string_view(argv[1])=="--probe-boot")
            return probe_original_boot(api,argv[2]);
        require(argc==1,"usage: runtime-bridge-static-test [--inspect-chd FILE | --probe-boot FILE]");
        std::cout<<"Static Rust backend: no shared bridge library required\n";
#else
        require(argc==2||argc==4,"usage: runtime-bridge-test <shared-library> [--inspect-chd FILE]");
        Api api(argv[1]);
        if(argc==4&&std::string_view(argv[2])=="--inspect-chd")
            return inspect_original(api,argv[3]);
        if(argc==4&&std::string_view(argv[2])=="--probe-boot")
            return probe_original_boot(api,argv[3]);
        require(argc==2,"unknown test argument");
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
        test_block_plan(api);
        test_discovery_bridge(api);
        test_indirect_discovery(api);
        test_bios_dispatch(api);
        test_discovered_irq(api);
        test_boot_image(api);
        test_relocated_code(api);
        test_relocated_irq(api);
        test_long_lazy_irq(api);
        test_irq_execution_budget(api);
        test_native_profile(api);
        test_lookup_cache(api);
        test_boot_metadata(api);
        test_deferred_device_stop(api);
        test_native_only_guard();
        test_dispatch_aliases(api);
        test_code_pool(api);
        test_lazy_dispatch(api);
        test_lazy_overlay(api);
        return 0;
    }catch(const std::exception& e){std::cerr<<"runtime bridge: "<<e.what()<<"\n";return 1;}
}
