// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <cstdint>
namespace ray2dream {
struct PresentationState {
    std::uint64_t render_serial=0, redraw_epoch=0, overlay_revision=0;
    std::uint32_t address=0, width=0, height=0;
    bool renderer=false, fps=false, menu=false;
    bool operator==(const PresentationState&) const = default;
};
// Only reuse a successful presentation of the same host-rendered image. Direct VRAM
// scanout may change without a render; menus and explicit redraw requests always win.
struct PresentationGate {
    PresentationState previous{};
    bool valid=false;
    bool reuse(const PresentationState& current, bool forced) const {
        return valid && !forced && current.renderer && !current.menu && previous==current;
    }
    void accept(const PresentationState& current) { previous=current; valid=true; }
    void invalidate() { valid=false; }
};
}
