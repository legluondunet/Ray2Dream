#pragma once
#include <cstdint>
namespace dream::render {
constexpr std::uint32_t oit_order_limit=1u<<26;
constexpr std::uint32_t oit_layers=16;
struct PackedOitFragment { float depth; std::uint32_t order_factors, colour; };
static_assert(sizeof(PackedOitFragment)==12);
constexpr bool oit_draw_fits(std::uint32_t sequence, std::uint32_t vertices) noexcept {
    return sequence<=oit_order_limit && vertices<=oit_order_limit-sequence;
}
constexpr std::uint32_t oit_pack_order(std::uint32_t order,std::uint32_t factors) noexcept {return (order<<6u)|(factors&63u);}
constexpr std::uint32_t oit_unpack_order(std::uint32_t packed) noexcept {return packed>>6u;}
constexpr std::uint32_t oit_unpack_factors(std::uint32_t packed) noexcept {return packed&63u;}
}
