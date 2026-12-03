#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
namespace dream::render {
enum class RegionSort { Unknown, Auto, PreSort };
// Type 2 region arrays use the 32-bit bank-interleaved VRAM address space.
// Only accept a terminated, single-pass, uniform-mode list. Mixed/multipass remains unsupported.
inline RegionSort region_sort(const std::uint32_t* regs, const std::uint8_t* vram, std::size_t size) {
    if (!regs || !vram || size != 0x800000 || !(regs[0x7c/4] & (1u<<21))) return RegionSort::Unknown;
    auto addr=regs[0x2c/4]&0x7ffffcu;
    auto word=[&](std::uint32_t a) {
        a &= 0x7ffffcu;
        auto off=(a&0x3ffffcu)*2+((a>>22)&1u)*4;
        std::uint32_t v; std::memcpy(&v,vram+off,4); return v;
    };
    bool seen[4096]{}; RegionSort mode=RegionSort::Unknown;
    for (unsigned i=0;i<4097;++i,addr+=24) {
        auto h=word(addr); bool empty=true;
        for(unsigned j=1;j<=5;++j) empty &= (word(addr+j*4)&0x80000000u)!=0;
        if(!empty) {
            unsigned tile=(h>>2)&4095u;
            if(seen[tile] || (h & (1u<<30)) || (h & (1u<<28))) return RegionSort::Unknown;
            seen[tile]=true;
            auto m=(h&(1u<<29))?RegionSort::PreSort:RegionSort::Auto;
            if(mode!=RegionSort::Unknown && m!=mode) return RegionSort::Unknown;
            mode=m;
        }
        if(h&(1u<<31)) return mode;
    }
    return RegionSort::Unknown;
}
} // namespace dream::render
