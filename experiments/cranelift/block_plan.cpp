// SPDX-License-Identifier: GPL-2.0-only
#include "block_plan.h"
#include <utility>
#include <algorithm>
#include "dream/runtime/hle/bios.h"
namespace ray2dream::cranelift {
static bool signature_matches(System& sys,uint32_t pc,const std::vector<uint16_t>& words);
bool BlockPlan::snapshot(System& sys,uint32_t pc,size_t count,std::vector<uint16_t>& out,size_t max_count){
    constexpr uint32_t base=0x8c000000u;
    if((pc&1u)||pc<base||count==0||count>max_count||count>mem::DcMemory::kRamSize/2)return false;
    const uint64_t offset=uint64_t(pc)-base;
    if(offset+count*2>mem::DcMemory::kRamSize)return false;
    // Inspect canonical RAM directly: instruction validation must not call MMIO or advance time.
    const auto* ram=sys.memory.ram();
    out.resize(count);
    for(size_t i=0;i<count;++i)
        out[i]=uint16_t(ram[offset+2*i]) | (uint16_t(ram[offset+2*i+1])<<8);
    return true;
}
bool BlockPlan::prepare(System& sys,uint32_t pc,size_t count){
    std::vector<uint16_t> words;
    if(!snapshot(sys,pc,count,words))return false;
    auto existing=entries_.find(pc);
    if(existing!=entries_.end()&&existing->second.words==words)return true;
    Code code=api_.acquire(words);
    if(!code)return false;
    erase_entry(pc);
    entries_.emplace(pc,Entry{std::move(words),std::move(code)});
    ++compilations_;
    return true;
}
void BlockPlan::configure_lazy(uint32_t base,size_t count){
    constexpr uint32_t ram_base=0x8c000000;
    if(image_count_||!entries_.empty()||base<ram_base||(base&1u)||count==0||
        count>mem::DcMemory::kRamSize/2||uint64_t(base-ram_base)+count*2>mem::DcMemory::kRamSize)
        throw std::runtime_error("invalid lazy RAM range");
    lazy_=true;image_base_=base;image_count_=count;
}
BlockPlan::Entry* BlockPlan::lookup_entry(uint32_t pc){
    if(!api_.lookup_cache_enabled){
        auto it=entries_.find(pc);
        return it==entries_.end()?nullptr:&it->second;
    }
    auto& slot=lookup_[lookup_index(pc)];
    if(slot.entry&&slot.key==pc){
        if(api_.profile_enabled)++api_.lookup_cache_hits;
        return slot.entry;
    }
    if(api_.profile_enabled)++api_.lookup_cache_misses;
    auto it=entries_.find(pc);
    if(it==entries_.end())return nullptr;
    slot={pc,&it->second};
    return slot.entry;
}
void BlockPlan::erase_entry(uint32_t pc){
    auto it=entries_.find(pc);
    if(it==entries_.end())return;
    if(const auto slot=it->second.delay_slot){
        auto owners=delay_owners_.find(slot);
        if(owners!=delay_owners_.end()){
            owners->second.erase(pc);
            if(owners->second.empty())delay_owners_.erase(owners);
        }
    }
    auto& slot=lookup_[lookup_index(pc)];
    if(slot.entry&&slot.key==pc)slot={};
    entries_.erase(it);
}
bool BlockPlan::known_delay_slot(System& sys,uint32_t pc){
    auto owners=delay_owners_.find(pc);
    if(owners==delay_owners_.end())return false;
    // Several overlapping prefixes may end at the same delayed branch.
    // Invalidate only owners whose RAM signature no longer matches.
    const std::vector<uint32_t> candidates(owners->second.begin(),owners->second.end());
    for(uint32_t owner:candidates){
        const auto it=entries_.find(owner);
        if(it!=entries_.end()&&!signature_matches(sys,owner,it->second.words))
            erase_entry(owner);
    }
    return delay_owners_.count(pc)!=0;
}
bool BlockPlan::prepare_lazy(System& sys,uint32_t pc){
    if(!lazy_||(pc&1u)||pc<image_base_||known_delay_slot(sys,pc))return false;
    const size_t offset=(pc-image_base_)/2;
    if(offset>=image_count_)return false;
    std::vector<uint16_t> words;
    if(!snapshot(sys,pc,std::min<size_t>(64,image_count_-offset),words))return false;
    const uint32_t span=api_.block_span(words.data(),words.size());
    const size_t count=span&0xffffu;
    const bool delay=(span&0x10000u)!=0;
    if((span&0xfffe0000u)||!count||count>words.size()||(delay&&count<2))return false;
    const uint32_t slot=pc+uint32_t((count-1)*2);
    if(delay){
        auto existing=entries_.find(slot);
        if(existing!=entries_.end()){
            if(signature_matches(sys,slot,existing->second.words))return false;
            erase_entry(slot);
        }
    }
    if(!prepare(sys,pc,count))return false;
    if(delay){entries_.at(pc).delay_slot=slot;delay_owners_[slot].insert(pc);}
    return true;
}
std::vector<DiscoveryEntry> BlockPlan::discover_and_prepare(System& sys,uint32_t base,size_t count,
    const std::vector<uint32_t>& seeds,size_t limit){
    if(lazy_||limit==0||limit>1000000||seeds.empty()||seeds.size()>limit)
        throw std::runtime_error("invalid discovery budget or seed list");
    std::vector<uint16_t> image;
    if(!snapshot(sys,base,count,image,mem::DcMemory::kRamSize/2))
        throw std::runtime_error("invalid discovery RAM image");
    std::unique_ptr<void,void(*)(void*)> report(api_.discover(image.data(),image.size(),base,seeds.data(),seeds.size(),limit),api_.plan_free);
    if(!report)throw std::runtime_error("static discovery failed");
    const auto n=api_.plan_count(report.get());
    if(n==0||n>4*limit)throw std::runtime_error("invalid discovery report length");
    std::vector<DiscoveryEntry> entries(n);
    if(api_.plan_copy(report.get(),entries.data(),entries.size())!=0)
        throw std::runtime_error("cannot copy discovery report");
    BlockPlan staged(api_);
    // Reuse compiled code for identical blocks, even when a new entry forces other blocks to split.
    // Shared handles preserve the old plan even if a later compile fails.
    auto next_seeds=seeds;
    for(const auto& item:entries){
        if(item.kind>DiscoveryEntry::RuntimeControl)
            throw std::runtime_error("invalid discovery report kind");
        if(item.kind!=DiscoveryEntry::Block){
            if(item.words!=0)throw std::runtime_error("invalid discovery diagnostic");
            continue;
        }
        if(item.words==0||item.words>64||item.pc<base||((item.pc-base)&1u)||
           uint64_t(item.pc-base)/2+item.words>image.size())
            throw std::runtime_error("invalid discovered block range");
        if(staged.entries_.count(item.pc))throw std::runtime_error("duplicate discovered block");
        std::vector<uint16_t> actual;
        if(!snapshot(sys,item.pc,item.words,actual))
            throw std::runtime_error("discovered block outside RAM");
        const size_t offset=(item.pc-base)/2;
        for(size_t i=0;i<actual.size();++i)
            if(actual[i]!=image[offset+i])throw std::runtime_error("RAM changed during discovery");
        auto old=entries_.find(item.pc);
        if(old!=entries_.end()&&old->second.words==actual){
            staged.entries_.emplace(item.pc,Entry{std::move(actual),old->second.code});
        }else{
            Code code=api_.acquire(actual);
            if(!code)throw std::runtime_error("discovered block compilation failed");
            staged.entries_.emplace(item.pc,Entry{std::move(actual),std::move(code)});
            ++staged.compilations_;
        }
    }
    lookup_.fill(LookupSlot{});
    entries_=std::move(staged.entries_);
    compilations_+=staged.compilations_;
    image_base_=base;image_count_=count;discovery_limit_=limit;seeds_=std::move(next_seeds);
    return entries;
}
// Allocation-free hot-path signature check. Every word is still checked.
static bool signature_matches(System& sys,uint32_t pc,const std::vector<uint16_t>& words){
    constexpr uint32_t base=0x8c000000;
    if((pc&1u)||pc<base||words.empty()||words.size()>64)return false;
    const uint64_t offset=uint64_t(pc)-base;
    if(offset+words.size()*2>mem::DcMemory::kRamSize)return false;
    const auto* ram=sys.memory.ram()+offset;
    for(size_t i=0;i<words.size();++i)
        if((uint16_t(ram[2*i])|(uint16_t(ram[2*i+1])<<8))!=words[i])return false;
    return true;
}
// Only the documented existing HLE entry points are callable here. The caller must
// explicitly supply the Bios instance belonging to sys; no arbitrary host function lookup.
static bool dispatch_bios(System& sys,hle::Bios& bios){
    auto& c=sys.ctx;
    auto& m=sys.memory;
    using B=hle::Bios;
    switch(canonical_ram_pc(c.pc)){
    case B::kHookSystem:bios.sys_system(c,m);break;
    case B::kHookFont:bios.sys_font(c,m);break;
    case B::kHookFlash:bios.sys_flashrom(c,m);break;
    case B::kHookGd:case B::kHookGd2:bios.sys_gdrom(c,m);break;
    case B::kHookMisc:bios.sys_misc(c,m);break;
    default:return false;
    }
    // A native BIOS service is a guest function and returns through the guest PR.
    // Exceptions/nonlocal returns must propagate, not be retried.
    c.pc=c.pr;
    return true;
}
BlockPlan::Result BlockPlan::run(System& sys,uint32_t end,size_t budget,hle::Bios* bios){
    size_t done=0,services=0;
    auto stop=[&](Stop reason,int status=0){return Result{reason,done,status,services};};
    while(true){
        if(sys.ctx.pc==end)return stop(Stop::ReachedEnd);
        if(done+services==budget)return stop(Stop::Budget);
        // Poll outside native frames; C++ nonlocal returns deliberately propagate.
        if(sys.ctx.cycles>=sys.ctx.next_event)sys.on_poll(sys.ctx,sys.memory);
        if(sys.ctx.pc==end)return stop(Stop::ReachedEnd);
        // BIOS pseudo-addresses are never translated as RAM, even if they fall in the image.
        const auto key=canonical_ram_pc(sys.ctx.pc);
        if(key>=hle::Bios::kHookSystem&&key<=hle::Bios::kHookGd2&&!(key&1u)){
            if(!bios||!dispatch_bios(sys,*bios))return stop(Stop::Missing);
            ++services;
            continue;
        }
        const bool sampled=api_.profile_enabled&&api_.profile.sample_next();
        const auto begin=sampled?ProfileClock::now():ProfileClock::time_point{};
        auto* entry=lookup_entry(key);
        if(!entry)return stop(Stop::Missing);
        if(!signature_matches(sys,key,entry->words)){
            erase_entry(key);
            return stop(Stop::Changed);
        }
        // A sample is recorded only for successful ordinary blocks. A failed
        // lookup, stop, or exception never causes any guest work to be repeated.
        ProfileSample sample;
        if(sampled)sample.lookup_ns=profile_ns(begin);
        const int status=execute_live(api_,entry->code.get(),sys,sampled?&sample:nullptr);
        if(sampled&&status==0)api_.profile.record(sample);
        ++done;
        if(status==10)return stop(Stop::ExceptionReturn,status);
        // No interpreter retry: a failed block may already have written memory.
        if(status!=0)return stop(Stop::Fault,status);
    }
}
BlockPlan::Result BlockPlan::run_resolving(System& sys,uint32_t end,size_t budget,size_t extension_budget,hle::Bios* bios){
    size_t done=0,attempted=0,services=0;
    while(true){
        auto result=run(sys,end,budget-done-services,bios);
        done+=result.blocks;result.blocks=done;
        services+=result.services;result.services=services;
        result.discoveries=attempted;
        if(result.stop!=Stop::Missing&&!(lazy_&&result.stop==Stop::Changed))return result;
        const auto pc=canonical_ram_pc(sys.ctx.pc);
        if(pc>=hle::Bios::kHookSystem&&pc<=hle::Bios::kHookGd2)return result;
        if(!image_count_||(pc&1u)||pc<image_base_||
            uint64_t(pc-image_base_)/2>=image_count_)return result;
        if(attempted==extension_budget)return {Stop::DiscoveryLimit,done,0,services,attempted};
        if(lazy_){
            ++attempted;
            if(!prepare_lazy(sys,pc))return {Stop::DiscoveryRejected,done,0,services,attempted};
            ++extensions_;
            continue;
        }
        // Re-running discovery with all known seeds rejects an indirect transfer into
        // a known delay slot and splits earlier blocks when a new valid leader appears.
        auto seeds=seeds_;
        if(std::find(seeds.begin(),seeds.end(),pc)!=seeds.end())
            return {Stop::DiscoveryRejected,done,0,services,attempted};
        seeds.push_back(pc);
        ++attempted;
        try{
            discover_and_prepare(sys,image_base_,image_count_,seeds,discovery_limit_);
        }catch(const std::runtime_error&){
            return {Stop::DiscoveryRejected,done,0,services,attempted};
        }
        ++extensions_;
        if(!entries_.count(pc))return {Stop::DiscoveryRejected,done,0,services,attempted};
    }
}
void BlockPlan::run_exception(System& sys,size_t budget,size_t extension_budget,hle::Bios* bios){
    if(!sys.in_exception_frame()||sys.advancing_for_device)
        throw std::runtime_error("native exception dispatcher outside a safe exception boundary");
    const auto result=run_resolving(sys,0xffffffffu,budget,extension_budget,bios);
    if(result.stop!=Stop::ExceptionReturn)
        throw std::runtime_error("native exception handler did not complete RTE: PC "+
            std::to_string(sys.ctx.pc)+", stop "+std::to_string(static_cast<int>(result.stop)));
}
}
