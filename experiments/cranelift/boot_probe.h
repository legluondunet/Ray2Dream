// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "block_plan.h"
#include <filesystem>
#include <span>

namespace ray2dream::cranelift {
struct BootImage { uint32_t base,entry; size_t words; };
// Prepare the actual existing Dreamcast boot context and copy the original bytes into RAM.
// No filesystem writes, external compiler, translated game data or renderer involved.
BootImage load_boot_image(System& sys,hle::Bios& bios,std::span<const char> bytes,
    uint32_t base,uint32_t entry);
// Local, read-only analysis of a verified original CHD. No executable mapping or game run.
int inspect_original(Api& api,const std::filesystem::path& path);
}
