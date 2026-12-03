#pragma once
#include <cstdint>

namespace dream::render {
struct PresentationScale { float x=1.0f, y=1.0f; };
// Fit an image's intended display aspect (which may differ from its pixel aspect)
// inside the drawable area. The source dimensions and sampling are not changed.
constexpr PresentationScale fit_presentation(std::uint32_t src_w, std::uint32_t src_h,
                                             std::uint32_t dst_w, std::uint32_t dst_h,
                                             float display_aspect=0.0f) noexcept {
    if (!src_w || !src_h || !dst_w || !dst_h) return {};
    const float image = display_aspect>0.0f ? display_aspect : float(src_w)/float(src_h);
    const float target = float(dst_w)/float(dst_h);
    return target>image ? PresentationScale{image/target,1.0f}
                        : PresentationScale{1.0f,target/image};
}
}
