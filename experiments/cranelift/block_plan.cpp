// SPDX-License-Identifier: GPL-2.0-only
#include "block_plan.h"
#include <utility>
namespace ray2dream::cranelift {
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
    Code code(api_.compile(words.data(),words.size()),api_.free_code);
    if(!code)return false;
    entries_.insert_or_assign(pc,Entry{std::move(words),std::move(code)});
    ++compilations_;
    return true;
}
std::vector<DiscoveryEntry> BlockPlan::discover_and_prepare(System& sys,uint32_t base,size_t count,
    const std::vector<uint32_t>& seeds,size_t limit){
    if(limit==0||limit>1000000||seeds.empty()||seeds.size()>limit)
        throw std::runtime_error("invalid discovery budget or seed list");
    std::vector<uint16_t> image;
    if(!snapshot(sys,base,count,image,mem::DcMemory::kRamSize/2))
        throw std::runtime_error("invalid discovery RAM image");
    Code report(api_.discover(image.data(),image.size(),base,seeds.data(),seeds.size(),limit),api_.plan_free);
    if(!report)throw std::runtime_error("static discovery failed");
    const auto n=api_.plan_count(report.get());
    if(n==0||n>4*limit)throw std::runtime_error("invalid discovery report length");
    std::vector<DiscoveryEntry> entries(n);
    if(api_.plan_copy(report.get(),entries.data(),entries.size())!=0)
        throw std::runtime_error("cannot copy discovery report");
    BlockPlan staged(api_);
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
        if(staged.entries_.count(item.pc)||!staged.prepare(sys,item.pc,item.words))
            throw std::runtime_error("discovered block compilation failed");
        const auto& actual=staged.entries_.at(item.pc).words;
        const size_t offset=(item.pc-base)/2;
        for(size_t i=0;i<actual.size();++i)
            if(actual[i]!=image[offset+i])throw std::runtime_error("RAM changed during discovery");
    }
    entries_=std::move(staged.entries_);
    compilations_+=staged.compilations_;
    return entries;
}
BlockPlan::Result BlockPlan::run(System& sys,uint32_t end,size_t budget){
    size_t done=0;
    while(true){
        if(sys.ctx.pc==end)return {Stop::ReachedEnd,done};
        if(done==budget)return {Stop::Budget,done};
        // Poll outside native frames; C++ nonlocal returns deliberately propagate.
        if(sys.ctx.cycles>=sys.ctx.next_event)sys.on_poll(sys.ctx,sys.memory);
        if(sys.ctx.pc==end)return {Stop::ReachedEnd,done};
        auto it=entries_.find(sys.ctx.pc);
        if(it==entries_.end())return {Stop::Missing,done};
        std::vector<uint16_t> current;
        if(!snapshot(sys,sys.ctx.pc,it->second.words.size(),current)||current!=it->second.words){
            entries_.erase(it);
            return {Stop::Changed,done};
        }
        const int status=execute_live(api_,it->second.code.get(),sys);
        ++done;
        if(status==10)return {Stop::ExceptionReturn,done,status};
        // No interpreter retry: a failed block may already have written memory.
        if(status!=0)return {Stop::Fault,done,status};
    }
}
}
