// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "multi_plan.h"
#include "dream/translator/config/game_config.h"
#include <filesystem>
#include <span>

namespace ray2dream::cranelift {
struct BootImage { uint32_t base,entry; size_t words; };
// Prepare the actual existing Dreamcast boot context and copy the original bytes into RAM.
// No filesystem writes, external compiler, translated game data or renderer involved.
BootImage load_boot_image(System& sys,hle::Bios& bios,std::span<const char> bytes,
    uint32_t base,uint32_t entry);
// Validate the existing per-edition metadata in link/load address spaces.
// The guest populates relocation RAM at runtime; do not copy it prematurely.
struct BootPlanConfig {
    struct Range { uint32_t base; size_t words; };
    std::vector<uint32_t> seeds;
    std::vector<Range> relocations;
};
BootPlanConfig boot_plan_config(const dream::translator::GameConfig& cfg,const BootImage& image);
void prepare_boot_plan(MultiPlan& plan,System& sys,const BootImage& image,const BootPlanConfig& cfg);
// Local, read-only analysis of a verified original CHD. No executable mapping or game run.
int inspect_original(Api& api,const std::filesystem::path& path);
// A deliberately bounded diagnostic entry, not the playable renderer/device runtime.
const char* stop_name(MultiPlan::Stop stop) noexcept;
struct BootProbeResult {
    MultiPlan::Result dispatch{MultiPlan::Stop::Missing,0};
    bool redirected=false;
    uint32_t redirect_pc=0;
};
BootProbeResult run_boot_probe(MultiPlan& plan,System& sys,hle::Bios& bios,
    uint32_t end,size_t budget,size_t discovery_budget);
int probe_original_boot(Api& api,const std::filesystem::path& path);
}
