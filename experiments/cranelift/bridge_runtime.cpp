// SPDX-License-Identifier: GPL-2.0-only
#include "bridge_runtime.h"

namespace ray2dream::cranelift {
std::shared_ptr<void> Api::acquire(const std::vector<uint16_t>& words){
    if(words.empty()||words.size()>64)return {};
    auto found=code_pool_.find(words);
    if(found!=code_pool_.end()){
        if(auto code=found->second.lock()){++pool_hits_;return code;}
        code_pool_.erase(found);
    }
    const auto begin=profile_enabled?ProfileClock::now():ProfileClock::time_point{};
    void* raw=compile(words.data(),words.size());
    if(profile_enabled){++profile.compile_calls;profile.compile_ns+=profile_ns(begin);}
    if(!raw)return {};
    std::shared_ptr<void> code(raw,free_code);
    ++pool_compilations_;
    // Bound the weak-key metadata even for a large or frequently rebuilt plan.
    constexpr size_t cap=65536;
    if(code_pool_.size()>=cap&&pool_compilations_%1024==0){
        for(auto it=code_pool_.begin();it!=code_pool_.end();){
            if(it->second.expired())it=code_pool_.erase(it);else ++it;
        }
    }
    if(code_pool_.size()<cap)code_pool_.emplace(words,code);
    return code;
}
void cpu_service(NativeState* s,uint32_t op,uint32_t n,uint32_t m) noexcept{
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
void unpack(const NativeState& s,sh4::Ctx& c){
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
// Timing is inclusive of CPU publication, memory access and synchronization;
// this is a subset of native_ns, not an additional disjoint stage.
struct BusTiming {
    ProfileSample* sample;
    ProfileClock::time_point begin;
    explicit BusTiming(ProfileSample* s):sample(s),begin(s?ProfileClock::now():ProfileClock::time_point{}){}
    ~BusTiming(){if(sample){++sample->bus_calls;sample->bus_ns+=profile_ns(begin);}}
};
uint32_t read_bus(NativeState* s,uint32_t addr,uint32_t width) noexcept{
    auto& frame=*reinterpret_cast<Frame*>(s);
    auto& bus=*frame.bus;
    BusTiming timing(frame.profile);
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
    }catch(...){if(frame.deferred)*frame.deferred=std::current_exception();s->fault=1;return 0;}
}
void write_bus(NativeState* s,uint32_t addr,uint32_t width,uint32_t val) noexcept{
    auto& frame=*reinterpret_cast<Frame*>(s);
    auto& bus=*frame.bus;
    BusTiming timing(frame.profile);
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
    }catch(...){if(frame.deferred)*frame.deferred=std::current_exception();s->fault=1;}
}
NativeState pack(const sh4::Ctx& c){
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
// Bus callbacks publish the live CPU state before device accesses. A failed
// block may therefore have observable partial effects and must never be retried.
int execute_live(Api& api,const void* code,System& sys,ProfileSample* sample){
    auto begin=sample?ProfileClock::now():ProfileClock::time_point{};
    std::exception_ptr deferred;
    Frame f{pack(sys.ctx),&sys.memory,&sys.ctx,&deferred,sample};
    if(sample){sample->pack_ns=profile_ns(begin);begin=ProfileClock::now();}
    int status=api.execute(code,&f.state,read_bus,write_bus,cpu_service);
    if(sample){sample->native_ns=profile_ns(begin);begin=ProfileClock::now();}
    // Device callbacks can request a normal stop (window closed, frame limit)
    // using non-std C++ exceptions. Preserve the original type, but rethrow
    // only after the native function and Rust ABI have returned.
    if(deferred){
        dream::fenv::apply(dream::fenv::from_fpscr(sys.ctx.fpscr));
        std::rethrow_exception(deferred);
    }
    if(status!=0)return status;
    auto& ctx=sys.ctx;
    unpack(f.state,ctx);dream::fenv::apply(dream::fenv::from_fpscr(ctx.fpscr));
    if(sample)sample->sync_ns=profile_ns(begin);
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
} // namespace ray2dream::cranelift
