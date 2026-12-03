#pragma once
#include <cstdint>
#include <algorithm>
#include "dream/render/oit_fragment.h"
namespace dream::render {
struct RenderSize { std::uint32_t width, height; };
constexpr RenderSize render_size(unsigned scale, bool full_hd) noexcept {
    return full_hd ? RenderSize{1920,1080} : RenderSize{640u*scale,480u*scale};
}
constexpr std::uint64_t oit_fragment_bytes(std::uint32_t w, std::uint32_t h) noexcept {
    return std::uint64_t(w)*h*oit_layers*sizeof(PackedOitFragment);
}
constexpr bool oit_extent_supported(std::uint32_t w, std::uint32_t h, std::uint64_t max_range) noexcept {
    return w && h && w<=1920u && h<=1080u && oit_fragment_bytes(w,h)<=max_range;
}
// Use the largest exact-aspect raster that fits the drawable and the tested FHD
// ceiling. Limit by Vulkan storage range before allocating any resources.
constexpr RenderSize adaptive_render_size(std::uint32_t w, std::uint32_t h,
                                          bool wide, std::uint64_t max_range) noexcept {
    const std::uint32_t x=wide?16u:4u, y=wide?9u:3u;
    std::uint32_t lo=0, hi=std::min(std::min(w,1920u)/x,std::min(h,1080u)/y);
    while(lo<hi) {
        const auto mid=lo+(hi-lo+1)/2;
        if(oit_extent_supported(mid*x,mid*y,max_range)) lo=mid;
        else hi=mid-1;
    }
    return {lo*x,lo*y};
}
constexpr bool same_size(RenderSize a,RenderSize b) noexcept {
    return a.width==b.width && a.height==b.height;
}
// Native Dreamcast geometry is still in 4:3 pixel coordinates. Full HD is an
// anisotropic sampling grid, not a change to the guest camera or framebuffer.
constexpr float output_aspect(bool wide, bool host_menu, bool full_hd_rendered) noexcept {
    return wide && !host_menu ? 16.0f/9.0f : full_hd_rendered ? 4.0f/3.0f : 0.0f;
}
}
