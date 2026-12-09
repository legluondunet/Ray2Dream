// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "bridge_runtime.h"
#include <map>
#include <memory>
#include <vector>
#include <set>
namespace dream::hle { class Bios; }

namespace ray2dream::cranelift {
// Supported direct-mapped SH-4 main RAM aliases. Preserve the architectural PC/PR;
// this canonicalizes only plan keys and never translates arbitrary MMU addresses.
inline uint32_t canonical_ram_pc(uint32_t pc) noexcept{
    const uint32_t segment=pc&0xe0000000u;
    if(segment!=0&&segment!=0x80000000u&&segment!=0xa0000000u)return pc;
    const uint32_t phys=pc&0x1fffffffu;
    if(phys>=0x0c000000u&&phys<0x0c000000u+mem::DcMemory::kRamSize)
        return phys|0x80000000u;
    return pc;
}
// Experimental RAM block plan with explicit or static discovery preparation. No disk cache.
// The caller owns Api and must keep it alive longer than the plan.
class BlockPlan {
public:
    enum class Stop { ReachedEnd, Budget, Missing, Changed, Fault, ExceptionReturn, DiscoveryLimit, DiscoveryRejected };
    struct Result { Stop stop; size_t blocks; int native_status=0; size_t services=0; size_t discoveries=0; };
    explicit BlockPlan(Api& api):api_(api){}
    BlockPlan(const BlockPlan&)=delete;
    BlockPlan& operator=(const BlockPlan&)=delete;
    bool prepare(System& sys,uint32_t pc,size_t words);
    // Configure a bounded range for on-demand compilation at the actual PC.
    void configure_lazy(uint32_t base,size_t count);
    // Replaces the old plan only after all discovered blocks compile successfully.
    std::vector<DiscoveryEntry> discover_and_prepare(System& sys,uint32_t base,size_t count,
        const std::vector<uint32_t>& seeds,size_t limit);
    // Budget counts native blocks plus explicitly enabled BIOS services.
    Result run(System& sys,uint32_t end,size_t budget,hle::Bios* bios=nullptr);
    // Explicitly opt in to incremental discovery on a missing PC, inside the original image only.
    // Never retry a block that executed and faulted. Lazy mode can rebuild a stale
    // block only when the signature check failed BEFORE any guest instruction ran.
    Result run_resolving(System& sys,uint32_t end,size_t budget,size_t extension_budget,hle::Bios* bios=nullptr);
    // Called by System after it creates an exception frame. Returns only on RTE.
    // NonLocalReturn deliberately propagates to the outer guest loop.
    void run_exception(System& sys,size_t budget,size_t extension_budget,hle::Bios* bios=nullptr);
    size_t extensions()const noexcept{return extensions_;}
    size_t compilations()const noexcept{return compilations_;}
    size_t size()const noexcept{return entries_.size();}
private:
    using Code=std::shared_ptr<void>;
    struct Entry { std::vector<uint16_t> words; Code code; uint32_t delay_slot=0; };
    Api& api_;
    std::map<uint32_t,Entry> entries_;
    // Non-owning direct-mapped lookup cache. std::map node addresses are
    // stable until erase; clear the affected slot before erasing a node
    // and all slots before replacing the map. RAM signatures are still checked.
    static constexpr size_t lookup_slots=4096;
    struct LookupSlot { uint32_t key=0; Entry* entry=nullptr; };
    std::array<LookupSlot,lookup_slots> lookup_{};
    static size_t lookup_index(uint32_t pc) noexcept{return (pc>>1)&(lookup_slots-1);}
    Entry* lookup_entry(uint32_t pc);
    size_t compilations_=0;
    uint32_t image_base_=0;
    size_t image_count_=0,discovery_limit_=0,extensions_=0;
    std::vector<uint32_t> seeds_;
    bool lazy_=false;
    std::map<uint32_t,std::set<uint32_t>> delay_owners_;
    void erase_entry(uint32_t pc);
    bool known_delay_slot(System& sys,uint32_t pc);
    bool prepare_lazy(System& sys,uint32_t pc);
    static bool snapshot(System& sys,uint32_t pc,size_t count,std::vector<uint16_t>& out,size_t max_count=64);
};
}
