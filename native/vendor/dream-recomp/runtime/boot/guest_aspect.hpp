#pragma once
#include <cstddef>
#include <cstdint>
namespace ray2dream {
// USA verified original: byte and projection coefficients written by 0c03703a.
// Refuse transient/uninitialized combinations, never write guest memory.
enum class GuestAspect { Unknown, Original, Wide };
inline GuestAspect guest_aspect(const std::uint8_t* ram, std::size_t size) {
    constexpr std::size_t off=0x0c52dc;
    if (!ram || size < off+12) return GuestAspect::Unknown;
    auto word=[&](std::size_t p) { return std::uint32_t(ram[p]) | (std::uint32_t(ram[p+1])<<8) | (std::uint32_t(ram[p+2])<<16) | (std::uint32_t(ram[p+3])<<24); };
    if (ram[off]==0 && word(off+4)==0x3f800000 && word(off+8)==0x3f800000) return GuestAspect::Original;
    if (ram[off]==1 && word(off+4)==0x3f999999 && word(off+8)==0x3f555555) return GuestAspect::Wide;
    return GuestAspect::Unknown;
}
}
