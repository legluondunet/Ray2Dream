// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "bridge_runtime.h"
#include <map>
#include <memory>
#include <vector>

namespace ray2dream::cranelift {
// Experimental, explicit RAM block plan. No automatic discovery or disk cache.
// The caller owns Api and must keep it alive longer than the plan.
class BlockPlan {
public:
    enum class Stop { ReachedEnd, Budget, Missing, Changed, Fault, ExceptionReturn };
    struct Result { Stop stop; size_t blocks; int native_status=0; };
    explicit BlockPlan(Api& api):api_(api){}
    BlockPlan(const BlockPlan&)=delete;
    BlockPlan& operator=(const BlockPlan&)=delete;
    bool prepare(System& sys,uint32_t pc,size_t words);
    Result run(System& sys,uint32_t end,size_t budget);
    size_t compilations()const noexcept{return compilations_;}
    size_t size()const noexcept{return entries_.size();}
private:
    using Code=std::unique_ptr<void,void(*)(void*)>;
    struct Entry { std::vector<uint16_t> words; Code code; };
    Api& api_;
    std::map<uint32_t,Entry> entries_;
    size_t compilations_=0;
    static bool snapshot(System& sys,uint32_t pc,size_t count,std::vector<uint16_t>& out);
};
}
