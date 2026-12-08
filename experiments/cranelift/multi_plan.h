// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "block_plan.h"

namespace ray2dream::cranelift {
// Explicit disjoint guest RAM images. Secondary ranges are discovered only when
// execution actually reaches them, after the guest has populated their contents.
// Register all ranges before dispatch; no automatic RAM-wide scanning.
class MultiPlan {
public:
    using Stop=BlockPlan::Stop;
    using Result=BlockPlan::Result;
    explicit MultiPlan(Api& api,bool lazy=false):api_(api),lazy_(lazy){}
    bool lazy()const noexcept{return lazy_;}
    void add_range(uint32_t base,size_t count,size_t limit);
    void prepare(System& sys,uint32_t base,const std::vector<uint32_t>& seeds);
    Result run(System& sys,uint32_t end,size_t budget,size_t discovery_budget,hle::Bios* bios=nullptr);
    void run_exception(System& sys,size_t budget,size_t discovery_budget,hle::Bios* bios=nullptr);
    struct ExceptionStats {
        uint64_t started=0,returned=0,blocks=0,services=0,max_work=0,max_cycles=0;
        uint32_t max_work_entry=0;
    };
    const ExceptionStats& exception_stats()const noexcept{return exception_stats_;}
    size_t compilations()const noexcept;
private:
    struct Region {
        uint32_t base;
        size_t count,limit;
        bool prepared=false;
        BlockPlan plan;
        Region(Api& api,uint32_t b,size_t c,size_t l):base(b),count(c),limit(l),plan(api){}
        bool contains(uint32_t pc)const noexcept{
            return !(pc&1u)&&pc>=base&&uint64_t(pc-base)/2<count;
        }
    };
    Region* find(uint32_t pc)const noexcept;
    ExceptionStats exception_stats_;
    Api& api_;
    bool lazy_;
    std::vector<std::unique_ptr<Region>> regions_;
};
}
