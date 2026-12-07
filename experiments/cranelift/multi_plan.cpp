// SPDX-License-Identifier: GPL-2.0-only
#include "multi_plan.h"
#include "boot_probe.h"
#include <cstdio>
#include "dream/runtime/hle/bios.h"

namespace ray2dream::cranelift {
void MultiPlan::add_range(uint32_t base,size_t count,size_t limit){
    constexpr uint32_t ram_base=0x8c000000;
    if(base<ram_base||(base&1u)||count==0||count>mem::DcMemory::kRamSize/2||
        limit==0||limit>1000000||uint64_t(base-ram_base)+count*2>mem::DcMemory::kRamSize)
        throw std::runtime_error("invalid dispatcher RAM range");
    const auto end=uint64_t(base)+count*2;
    for(const auto& r:regions_)
        if(uint64_t(base)<uint64_t(r->base)+r->count*2&&uint64_t(r->base)<end)
            throw std::runtime_error("overlapping dispatcher RAM ranges");
    auto region=std::make_unique<Region>(api_,base,count,limit);
    if(lazy_){region->plan.configure_lazy(base,count);region->prepared=true;}
    regions_.push_back(std::move(region));
}
MultiPlan::Region* MultiPlan::find(uint32_t pc)const noexcept{
    pc=canonical_ram_pc(pc);
    for(const auto& r:regions_)if(r->contains(pc))return r.get();
    return nullptr;
}
void MultiPlan::prepare(System& sys,uint32_t base,const std::vector<uint32_t>& seeds){
    auto* r=find(base);
    if(lazy_||!r||r->base!=base)throw std::runtime_error("unknown dispatcher RAM range");
    r->plan.discover_and_prepare(sys,r->base,r->count,seeds,r->limit);
    r->prepared=true;
}
size_t MultiPlan::compilations()const noexcept{
    size_t count=0;
    for(const auto& r:regions_)count+=r->plan.compilations();
    return count;
}
MultiPlan::Result MultiPlan::run(System& sys,uint32_t end,size_t budget,size_t discovery_budget,hle::Bios* bios){
    size_t blocks=0,services=0,discoveries=0;
    auto stop=[&](Stop reason,int status=0){return Result{reason,blocks,status,services,discoveries};};
    while(true){
        const auto pc=sys.ctx.pc;
        if(pc==end)return stop(Stop::ReachedEnd);
        if(blocks+services==budget)return stop(Stop::Budget);
        // HLE may be reached exactly at a budget boundary. Resume through an
        // existing plan so the BIOS service follows the same dispatch rules.
        Region* r=nullptr;
        const auto key=canonical_ram_pc(pc);
        if(key>=hle::Bios::kHookSystem&&key<=hle::Bios::kHookGd2){
            if(!bios)return stop(Stop::Missing);
            for(const auto& candidate:regions_)if(candidate->prepared){r=candidate.get();break;}
        }else r=find(pc);
        if(!r)return stop(Stop::Missing);
        if(!r->prepared){
            if(discoveries==discovery_budget)return stop(Stop::DiscoveryLimit);
            ++discoveries;
            try{prepare(sys,r->base,{key});}
            catch(const std::runtime_error&){return stop(Stop::DiscoveryRejected);}
        }
        auto result=r->plan.run_resolving(sys,end,budget-blocks-services,
            discovery_budget-discoveries,bios);
        blocks+=result.blocks;services+=result.services;discoveries+=result.discoveries;
        if(result.stop!=Stop::Missing)return stop(result.stop,result.native_status);
        // A missing PC is a normal handoff only to a different registered range.
        auto* next=find(sys.ctx.pc);
        if(!next||next==r)return stop(Stop::Missing);
    }
}
void MultiPlan::run_exception(System& sys,size_t budget,size_t discovery_budget,hle::Bios* bios){
    if(!sys.in_exception_frame()||sys.advancing_for_device)
        throw std::runtime_error("multi-range exception dispatch outside safe boundary");
    const auto result=run(sys,0xffffffffu,budget,discovery_budget,bios);
    if(result.stop!=Stop::ExceptionReturn){
        char reason[320];
        std::snprintf(reason,sizeof reason,
            "multi-range exception handler did not complete RTE: PC 0x%08x, stop %s (%d), blocks %zu/%zu, services %zu, discoveries %zu/%zu, native status %d",
            sys.ctx.pc,stop_name(result.stop),static_cast<int>(result.stop),
            result.blocks,budget,result.services,result.discoveries,discovery_budget,result.native_status);
        throw std::runtime_error(reason);
    }
}
}
