// SPDX-License-Identifier: GPL-2.0-only
#include "dream/runtime/sh4/abi.h"
#include <cstdio>
#include <string_view>
#include <vector>
namespace dream::sh4 {
namespace {
using Group = std::pair<const FunctionEntry*, std::size_t>;
std::vector<Group>& west() { static std::vector<Group> groups; return groups; }
std::vector<Group>& japan() { static std::vector<Group> groups; return groups; }
}
void register_west_functions(const FunctionEntry* entries, std::size_t count) noexcept { west().emplace_back(entries, count); }
void register_japan_functions(const FunctionEntry* entries, std::size_t count) noexcept { japan().emplace_back(entries, count); }
bool select_ray2dream_region(std::string_view product) {
    static bool selected = false;
    if (selected) return false;
    const bool jap = product == "T17703M";
    if (!jap && product != "17707N" && product != "17707D") return false;
    const auto& groups = jap ? japan() : west();
    if (groups.empty()) return false;
    std::size_t count = 0;
    for (const auto& [entries, size] : groups) { register_functions(entries, size); count += size; }
    selected = true;
    std::printf("Ray2Dream translation: %s (%zu units, %zu entries)\n", jap ? "JAP" : "USA/EUR", groups.size(), count);
    return true;
}
}
