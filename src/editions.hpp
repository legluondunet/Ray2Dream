// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <cstddef>
#include <string_view>
namespace ray2dream {
struct Edition {
    std::string_view region, product, revision, boot_sha256, ip_sha256;
    std::size_t boot_size;
};
inline constexpr Edition editions[] = {
    {"EUR", "17707D", "V1.002", "a6e06cf4ffb054b39d5efe8b728b6a3f009feca27b31c3c232a415b19114e1ce", "5b6f1f5a9af95ba58b65a265e89b3ccf092e86868493e85768d566a7248591bd", 935648},
    {"JAP", "T17703M", "V1.009", "33ed9660aba617ae09bfe83a542f69d3c0215bd7fe3d9805e29ad60e3a5758f3", "5dcdbef1690785eeaec05a9a7626a6935e86ff83b7b3c574467955f1e23e0514", 932896},
    {"USA", "17707N", "V1.003", "9e34357880d5fbbca1559ce8797baed66c6b4370e967b2af23f07cba9b3a7099", "7af200eaa5a84c42dea3df08d90cb0568a3a33b333015502cbd3ddbfa3685d5b", 935648},
};
inline constexpr const Edition* identify(std::string_view product, std::string_view revision,
    std::string_view boot_hash, std::string_view ip_hash, std::size_t size) {
    for (const auto& e : editions)
        if (e.product == product && e.revision == revision && e.boot_sha256 == boot_hash &&
            e.ip_sha256 == ip_hash && e.boot_size == size) return &e;
    return nullptr;
}
}
