// Generic launcher (WP2.6 acceptance, WP3.1): boots a translated title on the runtime without any
// graphics and reports what it did. Each game target compiles this file together with its emitted
// units; the per-game TOML says what to load.
//
//   <game>_boot --config games/crazytaxi/crazytaxi.toml [--stop-on-ta] [--max-frames N]
//               [--max-seconds S] [--report FILE]
//
// Exit code 0 when the run reached the requested stop (the first TA FIFO write with --stop-on-ta,
// otherwise the frame or time limit), 1 on a fault, 2 on a setup error.
#include <algorithm>
#include <array>
#include <chrono>
#include "presentation_gate.hpp"
#include "aspect_probe.hpp"
#include "guest_aspect.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#if defined(__APPLE__) || defined(__linux__)
#include <execinfo.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#include <ctime>
#include <fstream>
#include <iterator>
#include <string>
#include <unordered_map>
#include <vector>
#include <utility>

#include "dream/runtime/aica/aica.h"
#include "dream/runtime/aica/rtc.h"
#include "dream/runtime/gdrom/disc.h"
#include "dream/runtime/hle/bios.h"
#include "dream/runtime/holly/g2dma.h"
#include "dream/runtime/holly/sysblock.h"
#include "dream/runtime/maple/maple.h"
#include "dream/runtime/mem/dc_memory.h"
#include "dream/runtime/pvr/core.h"
#include "dream/runtime/sh4/abi.h"
#include "dream/runtime/sh4/dmac.h"
#include "dream/runtime/sh4/ops.h"
#include "dream/runtime/system.h"
#include "state_codec.hpp"
#ifdef DREAM_DEV_INTERPRETER
#include "dream/runtime/devinterp/interpreter.h"
#include "dream/runtime/devinterp/replay.h"
#endif
#include "dream/translator/config/game_config.h"
#ifdef DREAM_WITH_AUDIO
#include "dream/audio/sink.h"
#endif
#ifdef DREAM_WITH_RENDERER
#include <thread>

#include "dream/render/background.h"
#include "dream/render/render_resolution.h"
#include "dream/render/display_list.h"
#include "dream/render/framebuffer.h"
#include "dream/render/input_menu.h"
#include "dream/render/overlay.h"
#include "dream/render/vk/offscreen.h"
#include "dream/render/vk/present.h"
#include "dream/render/vk/renderer.h"
#include "dream/render/vk/window.h"
#endif

namespace {

struct StopRun {
    const char* why;
};

// The guest program counter in the context is only refreshed where the emitted code checks for an
// interrupt, so it names the last such point and not the instruction that faulted. The host stack
// does name it: every guest function is a real C++ function called `fn_<address>`, so walking the
// host stack and keeping those frames gives the guest call chain exactly, innermost first. Cheap,
// and it needs nothing tracked while the run is going well.
void print_guest_backtrace() {
#if defined(__APPLE__) || defined(__linux__)
    void* frames[64];
    const int n = ::backtrace(frames, 64);
    char** names = ::backtrace_symbols(frames, n);
    if (!names)
        return;
    std::fprintf(stderr, "  guest call chain (innermost first):\n");
    unsigned shown = 0;
    for (int i = 0; i < n && shown < 12; ++i) {
        // Keep the emitted guest functions and drop the runtime's own frames, which are the same
        // half-dozen every time and say nothing about the title.
        const char* fn = std::strstr(names[i], "fn_0c");
        if (!fn)
            fn = std::strstr(names[i], "fn_8c");
        if (!fn)
            continue;
        char addr[16] = {};
        std::snprintf(addr, sizeof addr, "%.11s", fn);
        std::fprintf(stderr, "    %s\n", addr);
        ++shown;
    }
    if (shown == 0)
        std::fprintf(stderr,
                     "    (no emitted frames on the stack; the fault is in the runtime "
                     "or in interpreted code)\n");
    // Translated units have hidden visibility, so backtrace_symbols may only give
    // a module-relative offset. Preserve those offsets for offline symbolization.
    if (std::getenv("RAY2DREAM_TRACE_FIRST_FAULT")) {
        std::fprintf(stderr, "  native stack for offline symbolization:\n");
        for (int i=0;i<n;++i) std::fprintf(stderr,"    frame %d: %s\n",i,names[i]);
    }
    std::free(names);
#elif defined(_WIN32)
    void* frames[64];
    const auto n=CaptureStackBackTrace(0,64,frames,nullptr);
    const auto base=reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    std::fprintf(stderr,"  native stack for offline symbolization (PE image base %llx):\n",static_cast<unsigned long long>(base));
    for (unsigned i=0;i<n;++i) {
        HMODULE module=nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,reinterpret_cast<LPCWSTR>(frames[i]),&module);
        if (reinterpret_cast<std::uintptr_t>(module)==base)
            std::fprintf(stderr,"    frame %u: Ray2Dream.exe+0x%llx\n",i,static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(frames[i])-base));
        else std::fprintf(stderr,"    frame %u: %p (external module)\n",i,frames[i]);
    }
#else
    std::fprintf(stderr, "  guest call chain: not available on this platform\n");
#endif
}

#ifdef DREAM_WITH_RENDERER
// The windowed mode (WP2.3 step 6). Nothing here is constructed without --window, so the default
// run stays exactly as headless as it was, which is what CI builds and what the emitter's
// differential tests use.
//
// The guest still nominates what is shown: at vertical blank the address in FB_R_SOF1 decides.
// What differs is where those pixels are read from.
//
//   the guest displays a buffer we rendered    the rendered image is shown directly, at whatever
//                                              resolution --scale asked for
//   the guest displays anything else           that buffer is decoded out of video memory, which
//                                              is how a title's own pixel writes appear
//
// What it deliberately does *not* do by default is write the rendered frame back into video
// memory. That is exact, and it is what a render to texture needs, but on Crazy Taxi the write
// lands on top of texture data the title has in the same memory and erases its logo. Until the
// written region can be worked out precisely enough to be safe, --framebuffer-writeback turns it
// on and the default leaves video memory alone. Flycast reaches the same conclusion from the other
// direction: its framebuffer emulation is off unless a title needs it.
struct Live {
    Live(dream::mem::DcMemory& memory, const dream::pvr::Core& pvr) : memory_(memory), pvr_(pvr) {}
    ~Live() {
        if (window.context().device()) vkDeviceWaitIdle(window.context().device());
        if (transition_trace) std::fclose(transition_trace);
    }

    // `scale` multiplies the resolution the geometry is drawn at. The frame is resampled back to
    // the guest's own framebuffer on the way into video memory, so a higher setting sharpens the
    // geometry without lying to the guest about the size of its screen.
    bool start(unsigned scale, bool validation, const std::string& title) {
        auto size = dream::render::render_size(scale, full_hd);
        const bool require_oit = adaptive_resolution || full_hd || scale == 2;
        if (!window.create(title.c_str(), 960, 720, validation)) {
            error = window.error();
            return false;
        }
        const bool wants_oit = std::getenv("RAY2DREAM_PIXEL_SORT") != nullptr;
        bool oit=wants_oit && (adaptive_resolution || full_hd || scale<=2) && window.context().caps().fragment_stores_and_atomics && window.context().caps().geometry_shader;
        // Never silently switch the experimental 2x test to strip sorting.
        if (wants_oit && require_oit && !oit) {
            error = "HD pixel sorting requires fragment stores/atomics and geometry shaders";
            return false;
        }
        if (adaptive_resolution) {
            VkPhysicalDeviceProperties props{};
            vkGetPhysicalDeviceProperties(window.context().physical_device(),&props);
            storage_limit=oit ? props.limits.maxStorageBufferRange : UINT64_MAX;
            const auto e=window.extent();
            size=dream::render::adaptive_render_size(e.width,e.height,widescreen_output,storage_limit);
            if(!size.width || !size.height) {
                error="No supported adaptive raster for the drawable and GPU storage limit"; return false;
            }
        }
        const auto w=size.width,h=size.height;
        if (oit && (!offscreen.create(window.context(),w,h,true) || !renderer.create(window.context(),offscreen.render_pass(),true,offscreen.extent()))) {
            std::fprintf(stderr,"Ray2Dream: per-pixel sort unavailable: %s %s%s\n",offscreen.error().c_str(),renderer.error().c_str(),require_oit?"":"; legacy fallback");
            if (require_oit) {
                error = "HD pixel sorting allocation failed: " + offscreen.error() + " " + renderer.error();
                return false;
            }
            renderer.destroy();offscreen.destroy();oit=false;
        }
        if (!oit && !offscreen.create(window.context(), w, h)) {
            error = offscreen.error();
            return false;
        }
        // The renderer's pipelines are built against the offscreen render pass, not the window's:
        // that is where the geometry is drawn.
        if (!oit && !renderer.create(window.context(), offscreen.render_pass())) {
            error = renderer.error();
            return false;
        }
        if (!presenter.create(window.context(), window.render_pass())) {
            error = presenter.error();
            return false;
        }
        std::printf("Ray2Dream pixel sort: enabled=%d\n",int(oit));
        renderer.set_memory(memory_.vram(), dream::mem::DcMemory::kVramSize,
                            pvr_.reg_block() + 0x1000 / 4, palette_format());
        if (std::getenv("RAY2DREAM_TRACE_TRANSITIONS")) {
            transition_trace = std::fopen("transition-trace.txt", "w");
            if (transition_trace)
                std::fprintf(transition_trace, "# R: guest frame, render serial, raw W_SOF1 R_SOF1 W_CTRL R_CTRL LINESTRIDE X_CLIP Y_CLIP PARAM_BASE, texture TCW:TSP pairs\n# V: guest frame, render serial, scanout address, latest target address, renderer source, display enabled\n# B: burst id, guest frame\n");
            else std::fprintf(stderr, "Ray2Dream: cannot open transition trace\n");
        }
        std::printf("window: %s, drawing at %ux%u\n", window.context().caps().device_name.c_str(),
                    w, h);
        return true;
    }

    void update_guest_aspect(std::uint64_t frame) {
        if (auto_guest_aspect) {
            const auto detected=ray2dream::guest_aspect(memory_.ram(), dream::mem::DcMemory::kRamSize);
            if (detected!=ray2dream::GuestAspect::Unknown) {
                const bool wide=detected==ray2dream::GuestAspect::Wide;
                if (!aspect_seen || wide!=widescreen_output) {
                    aspect_seen=true;
                    widescreen_output=wide;
                    presentation_gate.invalidate();
                    std::printf("Ray2Dream guest aspect: %s (automatic), frame=%llu\n",wide?"16:9":"4:3",static_cast<unsigned long long>(frame));
                }
            }
        }
    }

    void resize_adaptive_target(std::uint64_t frame) {
        using namespace dream::render;
        if (!adaptive_resolution || window.minimized()) return;
        const auto e=window.extent();
        const auto wanted=adaptive_render_size(e.width,e.height,widescreen_output,storage_limit);
        const RenderSize current{offscreen.width(),offscreen.height()};
        if (!wanted.width || !wanted.height) { pending_size={}; return; }
        if (!same_size(wanted,failed_size)) failed_size={};
        if (same_size(wanted,current) || same_size(wanted,failed_size)) {
            pending_size={}; return;
        }
        // A confirmed aspect change takes effect at the next render. Debounce
        // only drawable size changes while a window is being dragged/resized.
        const bool current_wide=std::uint64_t(current.width)*3!=std::uint64_t(current.height)*4;
        if (current_wide==widescreen_output) {
            if (!same_size(pending_size,wanted) || frame<pending_since) {
                pending_size=wanted; pending_since=frame; return;
            }
            if (frame-pending_since<12) return;
        }
        pending_size={};
        if (vkDeviceWaitIdle(window.context().device())!=VK_SUCCESS)
            throw std::runtime_error("adaptive raster: device wait failed");
        const bool oit=renderer.oit_enabled();
        // No stale scanout pointers or serials may refer to a destroyed target.
        // Guest memory and audio are intentionally untouched.
        targets_.clear(); pixels.clear(); primary_serial=secondary_serial=0;
        primary_address=secondary_address=0;
        latest_offscreen=displayed_offscreen=&offscreen;
        have_frame=from_renderer=false; presentation_gate.invalidate();
        second_offscreen.destroy(); second_ready=false;
        auto recreate=[&](RenderSize size) {
            offscreen.destroy();
            return offscreen.create(window.context(),size.width,size.height,oit) &&
                   renderer.rebind_target(offscreen.render_pass(),offscreen.extent());
        };
        if (!recreate(wanted)) {
            ++resolution_failures; failed_size=wanted;
            std::fprintf(stderr,"Ray2Dream adaptive raster: allocation %ux%u failed (%s %s); restoring %ux%u\n",
                         wanted.width,wanted.height,offscreen.error().c_str(),renderer.error().c_str(),current.width,current.height);
            if (!recreate(current))
                throw std::runtime_error("adaptive raster allocation and rollback failed; retry with --scale 2");
            return;
        }
        ++resolution_changes;
        std::printf("Ray2Dream adaptive raster: %ux%u -> %ux%u (drawable %ux%u, %s), frame=%llu\n",
            current.width,current.height,wanted.width,wanted.height,e.width,e.height,
            widescreen_output?"16:9":"4:3",static_cast<unsigned long long>(frame));
    }

    void reset_after_state() {
        vkDeviceWaitIdle(window.context().device());
        renderer.textures().invalidate();
        targets_.clear(); last_stream.clear(); pixels.clear();
        primary_serial=secondary_serial=0; primary_address=secondary_address=0;
        latest_offscreen=displayed_offscreen=&offscreen;
        have_frame=from_renderer=false; presentation_gate.invalidate();
        fps_mark={}; manual_render_pending=false;
    }
    // The guest has handed the hardware a display list. Draw it, then put the result where the
    // hardware would have put it.
    void render(const std::vector<std::uint32_t>& stream, std::uint64_t frame_number) {
        if (adaptive_resolution) {
            update_guest_aspect(frame_number);
            resize_adaptive_target(frame_number);
        }
        last_stream = stream;  // kept so F11 can write the list that drew what is on screen
        decoder.reset();
        decoder.feed_stream(stream.data(), stream.size());
        // The plane the whole frame sits on is not in the stream: the title writes it into the
        // parameter buffer and points a register at it. Without it the screen behind the geometry
        // is whatever the renderer cleared to.
        if (dream::render::add_background(decoder.frame(), pvr_.reg_block(), memory_.vram(),
                                          dream::mem::DcMemory::kVramSize))
            ++backgrounds;
        const dream::render::Frame& frame = decoder.frame();
        // PT_ALPHA_REF: the punch-through threshold the guest chose, which changes per scene.
        geometry.alpha_ref = static_cast<float>(pvr_.reg(0x11C) & 0xFFu) / 255.0f;
        dream::render::describe_fog(pvr_.reg_block(),geometry.fog);
        geometry.fog_enabled=std::getenv("RAY2DREAM_NO_FOG")==nullptr;
        geometry.shadows_enabled=std::getenv("RAY2DREAM_SHADOW_VOLUMES")!=nullptr;
        geometry.shadow_register=pvr_.reg(0x74);
        if(renderer.oit_enabled())geometry.sort_mode=dream::render::region_sort(pvr_.reg_block(),memory_.vram(),dream::mem::DcMemory::kVramSize);
        // Palette memory is re-read every render but only invalidates the cache when it has
        // actually changed, which is rare; dropping it every frame would decode every texture
        // every frame.
        if (renderer.textures().set_palette(pvr_.reg_block() + 0x1000 / 4, palette_format()))
            ++palette_changes;
        auto* destination = &offscreen;
        const auto address = dream::render::describe_render_target(pvr_.reg_block()).address;
        if (strict_scanout) {
            if (!primary_serial || primary_address == address) {
                destination = &offscreen;
            } else if (!secondary_serial || secondary_address == address) {
                if (!second_ready) {
                    second_ready = second_offscreen.create(window.context(), offscreen.width(), offscreen.height(),renderer.oit_enabled());
                    if (!second_ready) {
                        std::fprintf(stderr, "Ray2Dream: second target allocation failed; using legacy scanout\n");
                        strict_scanout = false;
                    }
                }
                if (strict_scanout) destination = &second_offscreen;
            } else {
                std::fprintf(stderr, "Ray2Dream: third render target %08x; using legacy scanout\n", address);
                strict_scanout = false;
            }
        }
        if (!destination->render(renderer, frame, geometry)) {
            if (!reported_error) {
                reported_error = true;
                std::fprintf(stderr, "render: %s\n", destination->error().c_str());
            }
            return;
        }
        ++rendered;
        latest_offscreen = destination;
        if (destination == &offscreen) { primary_address = address; primary_serial = rendered; }
        else { secondary_address = address; secondary_serial = rendered; }
        if (transition_trace) trace_render(frame, frame_number);
        // Synchronized diagnostic: the just-rendered pixels, current registers and
        // texture source memory are captured before optional framebuffer writeback.
        if (std::getenv("RAY2DREAM_PERIODIC_RENDER_CAPTURES") && capture_at &&
            render_captures < 8 && frame_number >= capture_at + 600ull * render_captures)
            capture_render(frame_number);
        if (manual_render_pending) {
            manual_render_pending = false;
            capture_render(frame_number, true);
        }
        write_back();
    }

    // Raw register values and unique texture descriptors are kept, rather than assuming
    // framebuffer and texture address spaces use the same byte layout. Diagnostics only.
    void trace_render(const dream::render::Frame& frame, std::uint64_t number) {
        std::vector<std::uint64_t> textures;
        for (const auto& list : frame.lists)
            for (const auto& poly : list) {
                if (!(poly.pcw & 8u)) continue;
                textures.push_back((std::uint64_t(poly.tcw) << 32) | poly.tsp);
                if (poly.tcw1 != 0xffffffffu && poly.tsp1 != 0xffffffffu)
                    textures.push_back((std::uint64_t(poly.tcw1) << 32) | poly.tsp1);
            }
        std::sort(textures.begin(), textures.end());
        textures.erase(std::unique(textures.begin(), textures.end()), textures.end());
        std::fprintf(transition_trace, "R %llu %llu %08x %08x %08x %08x %08x %08x %08x %08x",
                     static_cast<unsigned long long>(number), static_cast<unsigned long long>(rendered),
                     pvr_.reg(0x060), pvr_.reg(0x050), pvr_.reg(0x048), pvr_.reg(0x044),
                     pvr_.reg(0x04c), pvr_.reg(0x068), pvr_.reg(0x06c), pvr_.reg(0x020));
        for (auto key : textures)
            std::fprintf(transition_trace, " %08x:%08x", unsigned(key >> 32), unsigned(key));
        std::fputc('\n', transition_trace);
    }

    void transition_burst() {
        if (!transition_trace) return;
        if (window.pressed(dream::render::vk::Control::Capture) && transition_bursts < 3) {
            ++transition_bursts;
            transition_end = guest_frame + 180;
            transition_next = guest_frame;
            std::fprintf(transition_trace, "B %u %llu\n", transition_bursts,
                         static_cast<unsigned long long>(guest_frame));
            std::printf("Ray2Dream transition burst %u started at guest frame %llu\n",
                        transition_bursts, static_cast<unsigned long long>(guest_frame));
        }
        if (guest_frame < transition_end && guest_frame >= transition_next) {
            char name[96];
            std::snprintf(name, sizeof name, "transition-%u-%06llu.ppm", transition_bursts,
                          static_cast<unsigned long long>(guest_frame));
            screenshot_to(name);
            transition_next = guest_frame + 4;
        }
    }

    // True for a buffer the renderer has drawn into at some point. A title alternates between two
    // and does not swap the displayed one on every render, so asking whether the displayed buffer
    // is *the* most recent target is too strict; asking whether it is one of ours is the question
    // that matters. A buffer we have never rendered to holds pixels the title put there itself,
    // and those have to come out of video memory.
    bool rendered_into(std::uint32_t address) const {
        for (std::uint32_t a : targets_)
            if (a == address)
                return true;
        return false;
    }

    // Where the frame went, and optionally the frame itself. The address is always worked out,
    // because presentation needs to know which buffer holds what the renderer drew.
    void write_back() {
        dream::render::FramebufferInfo display;
        std::uint32_t w = kGuestWidth, h = kGuestHeight;
        if (dream::render::describe_framebuffer(pvr_.reg_block(), display)) {
            w = display.width;
            h = display.height;
        }
        dream::render::FramebufferInfo target;
        if (!dream::render::describe_write_framebuffer(pvr_.reg_block(), w, h, target))
            return;
        target_address = target.address;
        if (!rendered_into(target.address) && targets_.size() < 8)
            targets_.push_back(target.address);
        if (!writeback)
            return;
        if (!dream::render::encode_framebuffer(target, latest_offscreen->pixels(), latest_offscreen->width(),
                                               latest_offscreen->height(), memory_.vram(),
                                               dream::mem::DcMemory::kVramSize))
            return;
        ++written_back;
        // Whatever the cache decoded from those bytes is now out of date. A title that is merely
        // double buffering has nothing cached there and loses nothing; a title rendering a texture
        // gets the frame it just drew.
        const std::uint32_t bytes =
            (target.width + target.modulus) * target.height * bytes_per_written_pixel(target);
        // DREAM_NO_WRITEBACK_INVALIDATE holds the cache across the write, to tell a texture that
        // went wrong here apart from one that was already wrong: if the picture does not change,
        // the fault is not in this step.
        if (!std::getenv("DREAM_NO_WRITEBACK_INVALIDATE"))
            renderer.textures().invalidate_range(target.address, target.address + bytes);
    }

    // Vertical blank: show what the video hardware would be scanning out, and read the keyboard.
    // Returns false when the user has closed the window.
    bool present(std::uint64_t frame, std::uint64_t guest_cycles, bool skip_draw=false) {
        guest_frame = frame;
        auto mark=std::chrono::steady_clock::now();
        if (!window.poll())
            return false;
        bool aspect_sample = false;
        update_guest_aspect(frame);
        if (!auto_guest_aspect && !menu.is_open() && window.pressed(dream::render::vk::Control::ToggleAspect)) {
            widescreen_output = !widescreen_output;
            presentation_gate.invalidate();
            std::printf("Ray2Dream display aspect: %s (original game video setting must match), frame=%llu\n",
                widescreen_output ? "16:9" : "original", static_cast<unsigned long long>(frame));
        }
        if (!menu.is_open() && std::getenv("RAY2DREAM_TRACE_ASPECT") &&
            window.pressed(dream::render::vk::Control::AspectSample) && aspect_probe.sample_count()<12) {
            // F3 is independent of the F2 presentation toggle. Alternate expected labels;
            // the screenshot is the authoritative label. Do not scan RAM until exit.
            const bool expected_wide=(aspect_probe.sample_count()%2)==0;
            aspect_probe.record(expected_wide, memory_.ram(), dream::mem::DcMemory::kRamSize);
            aspect_sample=true;
            presentation_gate.invalidate();
            std::printf("Ray2Dream aspect probe: sample %u expected=%s frame=%llu (verify screenshot)\n",
                aspect_probe.sample_count(),expected_wide?"16:9":"4:3",static_cast<unsigned long long>(frame));
        }
        update_counter(guest_cycles);
        pump_menu();
        poll_wall+=std::chrono::duration<double>(std::chrono::steady_clock::now()-mark).count();
        if (skip_draw && !menu.is_open()) { presentation_gate.invalidate(); return true; }
        if (window.minimized()) {
            presentation_gate.invalidate();
            return true; // simulation/audio continue, without acquiring a hidden swapchain
        }

        dream::render::FramebufferInfo fb;
        const bool described = dream::render::describe_framebuffer(pvr_.reg_block(), fb);
        // The guest is displaying the buffer the renderer drew into, so show what was drawn rather
        // than a copy of it squeezed back through the guest's pixel format. This is also what makes
        // --scale visible: the window gets the full rendered resolution.
        from_renderer = described && fb.enabled && rendered_into(fb.address);
        displayed_offscreen = latest_offscreen;
        std::uint64_t displayed_serial = rendered;
        if (from_renderer && strict_scanout) {
            if (primary_serial && fb.address == primary_address) {
                displayed_offscreen = &offscreen;
                displayed_serial = primary_serial;
            } else if (secondary_serial && fb.address == secondary_address) {
                displayed_offscreen = &second_offscreen;
                displayed_serial = secondary_serial;
            } else {
                from_renderer = false;
            }
            if (from_renderer && displayed_serial != rendered) ++older_target_selected;
        }
        if (from_renderer) {
            shown = fb;
            shown.width = displayed_offscreen->width();
            shown.height = displayed_offscreen->height();
            have_frame = true;
        } else if (described && fb.enabled &&
                   dream::render::decode_framebuffer(fb, memory_.vram(),
                                                     dream::mem::DcMemory::kVramSize, pixels)) {
            shown = fb;
            have_frame = true;
            ++decoded_frames;
        }
        if (transition_trace) {
            std::fprintf(transition_trace, "V %llu %llu %08x %08x %d %d\n",
                static_cast<unsigned long long>(frame), static_cast<unsigned long long>(rendered),
                fb.address, target_address, int(from_renderer), int(described && fb.enabled));
            if (from_renderer)
                std::fprintf(transition_trace, "S %llu %llu %llu %08x\n",
                    static_cast<unsigned long long>(frame), static_cast<unsigned long long>(rendered),
                    static_cast<unsigned long long>(displayed_serial), fb.address);
            if (frame % 60 == 0) std::fflush(transition_trace);
        }
        if (!have_frame)
            return true;  // nothing displayable yet: the window keeps its cleared background

        const bool toast_active=std::chrono::steady_clock::now()<toast_until;
        if(toast_active!=toast_last) { presentation_gate.invalidate(); toast_last=toast_active; }
        const ray2dream::PresentationState state{displayed_serial,window.redraw_epoch(),
            (show_fps?fps_revision:0)+toast_revision,shown.address,shown.width,shown.height,
            from_renderer,show_fps,menu.is_open()};
        const bool forced=window.pressed(dream::render::vk::Control::ToggleFps) ||
            window.pressed(dream::render::vk::Control::Screenshot) ||
            window.pressed(dream::render::vk::Control::Capture);
        if (coalesce_present && presentation_gate.reuse(state,forced)) {
            ++coalesced;
            return true;
        }
        std::uint32_t image = 0;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        if (!window.begin_frame(image, cmd)) {
            presentation_gate.invalidate();
            window.recreate_swapchain();
            return true;
        }
        const std::uint32_t* source = from_renderer ? displayed_offscreen->pixels() : pixels.data();
        // Composited into the frame as it is handed to the GPU, so it costs no extra copy of the
        // picture. Deliberately not into the buffers screenshot() and capture() read: F12 and F11
        // are meant to produce the game's own pixels, which is what makes one comparable with
        // another and usable as a reference image.
        mark=std::chrono::steady_clock::now();
        bool uploaded;
        const bool direct_copy = gpu_present && from_renderer && !show_fps && !menu.is_open() && !toast_active
                                 && displayed_offscreen->transfer_source();
        if (direct_copy) {
            uploaded=presenter.upload_image(cmd, displayed_offscreen->transfer_source(), shown.width, shown.height);
            ++gpu_uploads;
        } else if (show_fps || menu.is_open() || toast_active)
            uploaded=presenter.upload(cmd, source, shown.width, shown.height,
                             [this,toast_active](std::uint32_t* px, std::uint32_t w, std::uint32_t h) {
                                 if (toast_active) { dream::render::TextStyle st; st.scale=std::max(2u,2u*(w/kGuestWidth)); dream::render::draw_text(px,w,w,h,8*st.scale, int(h)-int(14*st.scale),toast,st); }
                                 if (show_fps)
                                     draw_counter(px, w, h);
                                 // Last, so the screen sits over the counter rather than under it.
                                 if (menu.is_open())
                                     menu.draw(px, w, w, h, window.devices());
                             }, window.frame_slot());
        else
            uploaded=presenter.upload(cmd, source, shown.width, shown.height, {}, window.frame_slot());
        if (!direct_copy) ++cpu_uploads;
        upload_wall+=std::chrono::duration<double>(std::chrono::steady_clock::now()-mark).count();
        VkClearValue clears[2]{};
        clears[0].color = {{0.0f, 0.0f, 0.0f, 1.0f}};
        clears[1].depthStencil = {0.0f, 0};
        VkRenderPassBeginInfo rpbi{};
        rpbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        rpbi.renderPass = window.render_pass();
        rpbi.framebuffer = window.framebuffer(image);
        rpbi.renderArea.extent = window.extent();
        rpbi.clearValueCount = 2;
        rpbi.pClearValues = clears;
        vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
        const VkViewport viewport{0.0f,
                                  0.0f,
                                  static_cast<float>(window.extent().width),
                                  static_cast<float>(window.extent().height),
                                  0.0f,
                                  1.0f};
        const VkRect2D scissor{{0, 0}, window.extent()};
        vkCmdSetViewport(cmd, 0, 1, &viewport);
        vkCmdSetScissor(cmd, 0, 1, &scissor);
        presenter.draw(cmd, window.extent(), dream::render::output_aspect(widescreen_output, menu.is_open(), (full_hd || adaptive_resolution) && from_renderer));
        vkCmdEndRenderPass(cmd);
        if (!window.end_frame(image)) {
            presentation_gate.invalidate();
            window.recreate_swapchain();
        } else if (uploaded) {
            presentation_gate.accept(state);
        } else {
            presentation_gate.invalidate();
        }
        ++presented;
        if (aspect_sample && aspect_probe.count(false)+aspect_probe.count(true)<=12) {
            char name[64];
            std::snprintf(name,sizeof name,"aspect-sample-%02u-%s.ppm",
                aspect_probe.sample_count(), (aspect_probe.sample_count()%2) ? "16x9" : "4x3");
            screenshot_to(name);
        }
        if (window.pressed(dream::render::vk::Control::ToggleFps)) {
            show_fps = !show_fps;
            fps_mark = {};  // start the next average fresh rather than from whenever it last ran
        }
        if (window.pressed(dream::render::vk::Control::Screenshot))
            screenshot();
        if (window.pressed(dream::render::vk::Control::Capture)) {
            capture();
            if (manual_render_captures < 8) manual_render_pending = true;
        }
        // A diagnostic run can request repeated captures without changing normal --screenshot-at.
        if (screenshot_at && (presented == screenshot_at ||
            (std::getenv("RAY2DREAM_PERIODIC_SCREENSHOTS") && presented % screenshot_at == 0)))
            screenshot();
        if (capture_at && presented == capture_at)
            capture();
        transition_burst();
        return true;
    }

    // What the player is pressing, as a Maple controller sees it. The buttons are active low.
    //
    // Everything here comes through the player's bindings rather than off fixed keys, so a pad and
    // the keyboard are both live and either can be rebound. The stick and the triggers are read as
    // values rather than as flags: a real pad's travel reaches the guest, and a keyboard still
    // produces the extremes it always did, because a digital source reads a full 1.0.
    void read_controls(dream::maple::ControllerState& pad) const {
        using dream::render::PadControl;
        std::uint16_t held = 0;
        if (window.pad_held(PadControl::Up))
            held |= dream::maple::kUp;
        if (window.pad_held(PadControl::Down))
            held |= dream::maple::kDown;
        if (window.pad_held(PadControl::Left))
            held |= dream::maple::kLeft;
        if (window.pad_held(PadControl::Right))
            held |= dream::maple::kRight;
        if (window.pad_held(PadControl::A))
            held |= dream::maple::kA;
        if (window.pad_held(PadControl::B))
            held |= dream::maple::kB;
        if (window.pad_held(PadControl::X))
            held |= dream::maple::kX;
        if (window.pad_held(PadControl::Y))
            held |= dream::maple::kY;
        if (window.pad_held(PadControl::Start))
            held |= dream::maple::kStart;
        pad.buttons = static_cast<std::uint16_t>(0xFFFFu & ~held);
        pad.joy_x = dream::maple::axis_byte(window.pad_value(PadControl::StickLeft),
                                            window.pad_value(PadControl::StickRight));
        pad.joy_y = dream::maple::axis_byte(window.pad_value(PadControl::StickUp),
                                            window.pad_value(PadControl::StickDown));
        pad.ltrigger = dream::maple::trigger_byte(window.pad_value(PadControl::LeftTrigger));
        pad.rtrigger = dream::maple::trigger_byte(window.pad_value(PadControl::RightTrigger));
        // Bounded, quantized trace of what the guest actually sees, not just SDL events.
        static const bool trace = std::getenv("RAY2DREAM_TRACE_GAMEPAD") != nullptr;
        if (trace) {
            static unsigned lines = 0;
            static std::array<int, 5> last = {-1,-1,-1,-1,-1};
            auto bucket = [](unsigned v) { return v == 0 ? 0 : v == 255 ? 17 : 1 + int(v/16); };
            const std::array<int,5> now = {pad.buttons,bucket(pad.joy_x),bucket(pad.joy_y),bucket(pad.ltrigger),bucket(pad.rtrigger)};
            if (now != last && lines < 8000) {
                std::fprintf(stderr,"Ray2Dream input: guest buttons=%04x A=%d B=%d stick=%u,%u LT=%u RT=%u\n",
                    unsigned(pad.buttons), !(pad.buttons & dream::maple::kA), !(pad.buttons & dream::maple::kB),
                    unsigned(pad.joy_x),unsigned(pad.joy_y),unsigned(pad.ltrigger),unsigned(pad.rtrigger));
                ++lines;
                last = now;
            }
        }
    }

    // --- the binding screen --------------------------------------------------------------------

    // Its keys are the launcher's fixed ones, never the player's: rebinding the game's buttons can
    // never take away the way back out. Called once per poll, running or paused.
    void pump_menu() {
        using dream::render::vk::Control;
        // Escape does two things a keystroke apart: leave the screen, then end the run. The key has
        // to be let go before it means the second one. Without this, closing the screen with escape
        // re-arms quit under a finger that is still down, and one key repeat ends the run -- which
        // from the outside is indistinguishable from a crash.
        if (rearm_escape && !window.held(Control::Back)) {
            rearm_escape = false;
            window.set_escape_quits(true);
        }
        if (window.pressed(Control::Menu)) {
            if (menu.is_open())
                close_menu();
            else
                open_menu();
            return;
        }
        if (!menu.is_open())
            return;
        // A finished capture takes the frame to itself. The escape that cancelled one is also a
        // Back press, and closing the screen on it would make cancelling and leaving the same
        // keystroke.
        dream::render::Binding captured;
        bool cancelled = false;
        if (window.take_capture(captured, cancelled)) {
            menu.apply_capture(captured, cancelled);
            apply_bindings();
            return;
        }
        if (window.pressed(Control::Back)) {
            menu.back();  // one leaves a capture, a second leaves the screen
            if (!menu.is_open())
                close_menu();
            return;
        }
        if (window.pressed(Control::Up))
            menu.move(-1);
        if (window.pressed(Control::Down))
            menu.move(1);
        // The device row counts what is actually plugged in, so the selector wraps over the
        // keyboard and however many pads are connected right now.
        const unsigned devices = static_cast<unsigned>(window.devices().size());
        if (window.pressed(Control::Left))
            menu.adjust(-1, devices);
        if (window.pressed(Control::Right))
            menu.adjust(1, devices);
        if (window.pressed(Control::Start) || window.pressed(Control::A)) {
            if (menu.activate() == dream::render::InputMenu::Action::Close) {
                close_menu();
                return;
            }
            // Activating a binding row asks for an input; the window collects it for us.
            if (menu.awaiting())
                window.begin_capture();
        }
        apply_bindings();
    }

    void open_menu() {
        menu.open(window.bindings());
        bindings_dirty = false;
        rearm_escape = false;
        // While the screen is up, escape backs out of it rather than ending the run.
        window.set_escape_quits(false);
    }

    void close_menu() {
        menu.close();
        window.cancel_capture();
        rearm_escape = true;  // not until escape is released; see pump_menu()
        if (!bindings_dirty)
            return;
        bindings_dirty = false;
        if (bindings_path.empty()) {
            std::printf("bindings changed for this run only: no file to save them in\n");
            return;
        }
        if (save_bindings())
            std::printf("bindings saved to %s\n", bindings_path.c_str());
        else
            std::fprintf(stderr, "cannot write the bindings to %s\n", bindings_path.c_str());
    }

    // Applied live, so a rebound control works the moment it is bound rather than after a restart.
    // The file waits until the screen closes: a dead zone nudged five times is one save, not five.
    void apply_bindings() {
        if (!menu.dirty())
            return;
        menu.mark_saved();
        bindings_dirty = true;
        window.set_bindings(menu.bindings());
    }

    // A missing file is the ordinary first run, not a fault: the defaults are the layout the
    // launcher always had, so nothing needs to exist for the keyboard to work.
    void load_bindings() {
        dream::render::Bindings b = dream::render::Bindings::defaults();
        std::ifstream in(bindings_path, std::ios::binary);
        if (!bindings_path.empty() && in) {
            const std::string text((std::istreambuf_iterator<char>(in)),
                                   std::istreambuf_iterator<char>());
            std::string warnings;
            b = dream::render::Bindings::from_text(text, &warnings);
            if (!warnings.empty())
                std::fprintf(stderr, "%s:\n%s", bindings_path.c_str(), warnings.c_str());
            std::printf("bindings: %s\n", bindings_path.c_str());
        }
        window.set_bindings(b);
    }

    bool save_bindings() const {
        std::ofstream out(bindings_path, std::ios::binary);
        if (!out)
            return false;
        const std::string text = menu.bindings().to_text();
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        return static_cast<bool>(out);
    }

    // Averaged over a window rather than taken frame to frame: an instantaneous figure on a
    // 60 Hz display flickers between two integers and is unreadable, which is the usual reason an
    // on-screen counter gets turned off again. Half a second is long enough to settle and short
    // enough to react to a stutter.
    void update_counter(std::uint64_t guest_cycles) {
        const auto now = std::chrono::steady_clock::now();
        const double guest_s = static_cast<double>(guest_cycles) / 200e6;
        if (fps_mark == std::chrono::steady_clock::time_point{}) {
            fps_mark = now;
            fps_frames_at_mark = presented;
            fps_guest_at_mark = guest_s;
            return;
        }
        const double elapsed = std::chrono::duration<double>(now - fps_mark).count();
        if (elapsed < 0.5)
            return;
        ++fps_revision;
        fps_shown = static_cast<double>(presented - fps_frames_at_mark) / elapsed;
        speed_shown = (guest_s - fps_guest_at_mark) / elapsed;
        fps_mark = now;
        fps_frames_at_mark = presented;
        fps_guest_at_mark = guest_s;
    }

    // Drawn into the frame the presenter is about to upload, so its size follows --scale and it
    // stays the same size relative to the picture however the window is resized.
    void draw_counter(std::uint32_t* px, std::uint32_t w, std::uint32_t h) {
        char line[64];
        std::snprintf(line, sizeof line, "%.1f FPS  %.2fX", fps_shown, speed_shown);
        dream::render::TextStyle style;
        // One text pixel per two guest pixels at --scale 1, and the same apparent size at every
        // scale above it, so the counter neither disappears nor swamps the picture.
        style.scale = std::max(2u, 2u * (w / kGuestWidth));
        const int margin = static_cast<int>(4 * style.scale);
        dream::render::draw_text(px, w, w, h, margin, margin, line, style);
    }

    void screenshot() {
        char name[64];
        std::snprintf(name, sizeof name, "screenshot-%03u.ppm", screenshots++);
        screenshot_to(name);
        std::printf("wrote %s: presented frame %llu, guest frame %llu\n", name,
                    static_cast<unsigned long long>(presented),
                    static_cast<unsigned long long>(guest_frame));
    }

    void screenshot_to(const std::string& name) {
        // --screenshot-presented: what is actually on the screen, through the presenter, with the
        // overlays and the resolve. The default below is the game's own pixels instead, which is
        // what makes one screenshot comparable with another; this is for looking at the display
        // path itself, which nothing else can see.
        if (shot_presented) {
            std::vector<std::uint8_t> px;
            std::uint32_t w = 0, h = 0;
            if (window.read_pixels(px, w, h)) {
                if (FILE* pf = std::fopen(name.c_str(), "wb")) {
                    std::fprintf(pf, "P6\n%u %u\n255\n", w, h);
                    std::fwrite(px.data(), 1, px.size(), pf);
                    std::fclose(pf);
                }
                return;
            }
            std::fprintf(stderr, "could not read the presented image back\n");
            return;
        }
        FILE* f = std::fopen(name.c_str(), "wb");
        if (!f)
            return;
        std::fprintf(f, "P6\n%u %u\n255\n", shown.width, shown.height);
        const std::uint32_t* src = from_renderer ? displayed_offscreen->pixels() : pixels.data();
        const std::size_t n = static_cast<std::size_t>(shown.width) * shown.height;
        std::vector<unsigned char> rgb(n * 3);
        for (std::size_t i = 0; i < n; ++i) {
            const std::uint32_t p = src[i];
            rgb[i*3] = static_cast<unsigned char>(p);
            rgb[i*3+1] = static_cast<unsigned char>(p >> 8);
            rgb[i*3+2] = static_cast<unsigned char>(p >> 16);
        }
        if (std::fwrite(rgb.data(), 1, rgb.size(), f) != rgb.size())
            std::fprintf(stderr, "short screenshot write: %s\n", name.c_str());
        std::fclose(f);
    }

    // Everything needed to reproduce what is on screen right now, in one keypress: the picture, the
    // display list that drew it, video memory and the PVR registers from the same instant, and the
    // numbers that say where the run had got to. A report that comes with one of these can be
    // rendered again offline with dream_render_view; a report without one is a description of a
    // picture nobody else can see.
    void capture_render(std::uint64_t frame_number, bool manual=false) {
        char stem[64];
        if (manual) std::snprintf(stem,sizeof stem,"manual-render-capture-%03u",manual_render_captures++);
        else std::snprintf(stem,sizeof stem,"render-capture-%03u",render_captures++);
        const std::string base(stem);
        auto write=[&](const std::string& suffix,const void* bytes,std::size_t count) {
            if(FILE* f=std::fopen((base+suffix).c_str(),"wb")) {
                if(std::fwrite(bytes,1,count,f)!=count)
                    std::fprintf(stderr,"short write: %s%s\n",stem,suffix.c_str());
                std::fclose(f);
            }
        };
        write(".ta",last_stream.data(),last_stream.size()*sizeof(std::uint32_t));
        write(".vram",memory_.vram(),dream::mem::DcMemory::kVramSize);
        write(".vram.regs",pvr_.reg_block(),0x2000);
        if(FILE* f=std::fopen((base+".ppm").c_str(),"wb")) {
            const auto width=latest_offscreen->width(),height=latest_offscreen->height();
            std::fprintf(f,"P6\n%u %u\n255\n",width,height);
            const auto* rgba=latest_offscreen->pixels();
            if(rgba) {
                std::vector<unsigned char> rgb(static_cast<std::size_t>(width)*height*3);
                for(std::size_t i=0;i<rgb.size()/3;++i) {
                    const auto v=rgba[i];rgb[3*i]=v;rgb[3*i+1]=v>>8;rgb[3*i+2]=v>>16;
                }
                std::fwrite(rgb.data(),1,rgb.size(),f);
            }
            std::fclose(f);
        }
        if(FILE* f=std::fopen((base+".txt").c_str(),"w")) {
            std::fprintf(f,"render %llu guest frame %llu, words %zu\n",
                static_cast<unsigned long long>(rendered),static_cast<unsigned long long>(frame_number),last_stream.size());
            std::fclose(f);
        }
        std::printf("synchronized %s: render %llu guest frame %llu\n",stem,
            static_cast<unsigned long long>(rendered),static_cast<unsigned long long>(frame_number));
    }
    void capture() {
        char stem[64];
        std::snprintf(stem, sizeof stem, "capture-%03u", captures++);
        screenshot_to(std::string(stem) + ".ppm");
        if (!last_stream.empty()) {
            if (FILE* f = std::fopen((std::string(stem) + ".ta").c_str(), "wb")) {
                std::fwrite(last_stream.data(), 4, last_stream.size(), f);
                std::fclose(f);
            }
        }
        if (FILE* f = std::fopen((std::string(stem) + ".vram").c_str(), "wb")) {
            std::fwrite(memory_.vram(), 1, dream::mem::DcMemory::kVramSize, f);
            std::fclose(f);
        }
        if (FILE* f = std::fopen((std::string(stem) + ".vram.regs").c_str(), "wb")) {
            std::fwrite(pvr_.reg_block(), 4, 0x2000 / 4, f);
            std::fclose(f);
        }
        if (FILE* f = std::fopen((std::string(stem) + ".txt").c_str(), "w")) {
            std::fprintf(f, "guest frame %llu, presented frame %llu\n",
                         static_cast<unsigned long long>(guest_frame),
                         static_cast<unsigned long long>(presented));
            std::fprintf(f, "renders %llu, backgrounds %llu, written back %llu\n",
                         static_cast<unsigned long long>(rendered),
                         static_cast<unsigned long long>(backgrounds),
                         static_cast<unsigned long long>(written_back));
            std::fprintf(f, "textures: %u decoded, %u failed, %u overwritten\n",
                         renderer.textures().decoded, renderer.textures().failed,
                         renderer.textures().overwritten);
            std::fprintf(f, "display: %s\n", shown.describe().c_str());
            std::fprintf(f, "source: %s\n", from_renderer ? "the renderer" : "video memory");
            std::fprintf(f, "parameter words: %zu (latest render, not necessarily displayed target)\n", last_stream.size());
            std::fclose(f);
        }
        std::printf("captured %s.{ppm,ta,vram,vram.regs,txt} at guest frame %llu\n", stem,
                    static_cast<unsigned long long>(guest_frame));
    }

    dream::render::PaletteFormat palette_format() const {
        return static_cast<dream::render::PaletteFormat>(pvr_.reg(0x108) & 3u);
    }

    static unsigned bytes_per_written_pixel(const dream::render::FramebufferInfo& info) {
        switch (info.format) {
            case dream::render::FramebufferFormat::Rgb888:
                return 3;
            case dream::render::FramebufferFormat::Argb8888:
                return 4;
            default:
                return 2;
        }
    }

    static constexpr std::uint32_t kGuestWidth = 640, kGuestHeight = 480;

    dream::render::vk::Window window;
    dream::render::vk::Renderer renderer;
    dream::render::vk::Offscreen offscreen, second_offscreen;
    dream::render::vk::Offscreen* latest_offscreen = &offscreen;
    dream::render::vk::Offscreen* displayed_offscreen = &offscreen;
    bool strict_scanout = std::getenv("RAY2DREAM_STRICT_SCANOUT") != nullptr;
    bool second_ready = false;
    std::uint32_t primary_address = 0, secondary_address = 0;
    std::uint64_t primary_serial = 0, secondary_serial = 0, older_target_selected = 0;
    dream::render::vk::Presenter presenter;
    dream::render::DisplayList decoder;
    dream::render::vk::FrameGeometry geometry;
    dream::render::FramebufferInfo shown;
    std::vector<std::uint32_t> pixels;
    std::string error;
    std::uint64_t rendered = 0, written_back = 0, presented = 0, palette_changes = 0,
                  decoded_frames = 0, backgrounds = 0;
    bool coalesce_present=std::getenv("RAY2DREAM_COALESCE_PRESENT")!=nullptr;
    bool gpu_present=std::getenv("RAY2DREAM_GPU_PRESENT")!=nullptr;
    std::uint64_t gpu_uploads=0, cpu_uploads=0;
    ray2dream::PresentationGate presentation_gate;
    std::uint64_t coalesced=0, fps_revision=0;
    double poll_wall=0, upload_wall=0;
    std::uint32_t target_address = 0;
    std::uint64_t guest_frame = 0;
    FILE* transition_trace = nullptr;
    unsigned transition_bursts = 0;
    std::uint64_t transition_end = 0, transition_next = 0;
    std::vector<std::uint32_t> last_stream;
    unsigned screenshots = 0, captures = 0, render_captures = 0;
    unsigned manual_render_captures = 0;
    bool manual_render_pending = false;
    // The on-screen counter. Two numbers, because they answer different questions: how smooth it
    // looks (frames actually presented per second of wall clock) and whether it is keeping up
    // (guest time elapsed per second of wall clock, where 1.00x is the console's own pace).
    bool show_fps = false;
    bool widescreen_output = false;
    bool full_hd = false;
    bool adaptive_resolution = false;
    std::uint64_t storage_limit=UINT64_MAX, pending_since=0, resolution_changes=0, resolution_failures=0;
    dream::render::RenderSize pending_size{}, failed_size{};
    bool auto_guest_aspect = false, aspect_seen = false;
    ray2dream::AspectProbe aspect_probe;
    // The binding screen (F1, or a pad's select button). The guest is stopped while it is up, so
    // nobody rebinds a control mid-corner.
    dream::render::InputMenu menu;
    // Where a change is written back. Empty means this run only: --bindings was pointed nowhere
    // usable, or SDL could not name a settings directory on this host.
    std::string bindings_path;
    bool bindings_dirty = false;  // changed since the screen was opened
    // Escape closes the screen and also quits: quit stays disarmed until the key comes back up.
    bool rearm_escape = false;
    // --screenshot-at N / --capture-at N: the same thing F12 and F11 do, at the Nth presented
    // frame, for a run with nobody at the keyboard. These were environment variables, which is
    // fine for a one-off and wrong for something the documentation tells people to use.
    std::uint64_t screenshot_at = 0, capture_at = 0;
    std::chrono::steady_clock::time_point fps_mark{};
    std::uint64_t fps_frames_at_mark = 0;
    double fps_guest_at_mark = 0;
    double fps_shown = 0, speed_shown = 0;
    bool writeback = false;       // --framebuffer-writeback
    bool shot_presented = false;  // --screenshot-presented
    bool have_frame = false, from_renderer = false, reported_error = false;
    std::string toast; std::chrono::steady_clock::time_point toast_until{};
    std::uint64_t toast_revision=0; bool toast_last=false;
    void notify(const std::string& msg) { toast=msg; toast_until=std::chrono::steady_clock::now()+std::chrono::seconds(3); ++toast_revision; presentation_gate.invalidate(); }

private:
    dream::mem::DcMemory& memory_;
    const dream::pvr::Core& pvr_;
    std::vector<std::uint32_t> targets_;  // every buffer the renderer has drawn into
};
#endif  // DREAM_WITH_RENDERER

// The serial port Katana's debug output goes to (SCIF, 0xFFE80000): transmitted bytes are kept for
// the report; status reads say the FIFO is empty so polling senders never wait.
struct SerialCapture final : dream::mem::MmioHandler {
    std::string transmitted;
    std::uint32_t read(std::uint32_t addr, unsigned) override {
        switch (addr & 0xFFu) {
            case 0x10:
                return 0x0060u;  // SCFSR2: TEND | TDFE
            default:
                return 0;
        }
    }
    void write(std::uint32_t addr, std::uint32_t value, unsigned) override {
        if ((addr & 0xFFu) == 0x0C)
            transmitted.push_back(static_cast<char>(value & 0xFFu));
    }
};

std::string report_text(dream::System& sys, dream::hle::Bios& bios, const dream::pvr::Core& pvr,
                        const char* stop, double host_seconds, const std::vector<char>& image,
                        std::uint32_t image_base, const dream::maple::Bus& maple,
                        const dream::maple::Controller* pad_ptr,
                        const dream::maple::MemoryCard* card_ptr, const dream::aica::Aica& aica,
                        const dream::holly::G2Dma& g2, const dream::holly::SysBlock& sb,
                        const dream::sh4::Dmac& dmac) {
    std::string s;
    char buf[512];
    const double guest_s = static_cast<double>(sys.ctx.cycles) / 200e6;
    std::snprintf(buf, sizeof buf,
                  "stop: %s\nguest: %.3f s (%llu cycles), %llu frames, pc 0x%08x\nhost: %.2f s "
                  "(%.1fx real time)\n",
                  stop, guest_s, static_cast<unsigned long long>(sys.ctx.cycles),
                  static_cast<unsigned long long>(sys.spg.frames()), sys.ctx.pc, host_seconds,
                  host_seconds > 0 ? guest_s / host_seconds : 0.0);
    s += buf;
    std::snprintf(buf, sizeof buf, "interrupts delivered: %llu (max nesting %u), traps: %llu\n",
                  static_cast<unsigned long long>(sys.interrupts_delivered), sys.max_nesting,
                  static_cast<unsigned long long>(sys.traps_taken));
    s += buf;
    std::snprintf(buf, sizeof buf, "task-switching RTEs: %llu\n",
                  static_cast<unsigned long long>(sys.task_switch_rtes));
    s += buf;
    for (const auto& sw : sys.first_switches) {
        std::snprintf(buf, sizeof buf, "  rte from pc 0x%08x sp 0x%08x -> pc 0x%08x sp 0x%08x\n",
                      sw[0], sw[1], sw[2], sw[3]);
        s += buf;
    }
    s += "syscalls:";
    for (const auto& [k, v] : bios.counts) {
        std::snprintf(buf, sizeof buf, " %s=%llu", k.c_str(), static_cast<unsigned long long>(v));
        s += buf;
    }
    std::snprintf(buf, sizeof buf, "\nGD-ROM sectors read: %llu\n",
                  static_cast<unsigned long long>(bios.sectors_read));
    s += buf;
    std::snprintf(
        buf, sizeof buf,
        "PVR: %llu TA chunks, %llu list inits, %llu renders (%llu done), %llu frame swaps, "
        "%llu texture words, %llu yuv words\n",
        static_cast<unsigned long long>(pvr.ta.chunks),
        static_cast<unsigned long long>(pvr.list_inits),
        static_cast<unsigned long long>(pvr.renders),
        static_cast<unsigned long long>(pvr.renders_done),
        static_cast<unsigned long long>(pvr.frame_swaps),
        static_cast<unsigned long long>(pvr.texture_words),
        static_cast<unsigned long long>(pvr.yuv_words));
    s += buf;
    static const char* names[5] = {"opaque", "opaque-mod", "translucent", "translucent-mod",
                                   "punch-through"};
    for (unsigned i = 0; i < 5; ++i) {
        const auto& l = pvr.ta.lists[i];
        if (l.chunks == 0 && l.ends == 0)
            continue;
        std::snprintf(buf, sizeof buf,
                      "  %s: %u polygons, %u sprites, %u modvols, %u vertices, %u ends\n", names[i],
                      l.polygons, l.sprites, l.modvols, l.vertices, l.ends);
        s += buf;
    }
    if (card_ptr) {
        std::snprintf(buf, sizeof buf,
                      "memory card: %llu block reads, %llu block writes, %llu media-info reads, "
                      "%llu screen writes\n",
                      static_cast<unsigned long long>(card_ptr->block_reads),
                      static_cast<unsigned long long>(card_ptr->block_writes),
                      static_cast<unsigned long long>(card_ptr->media_info_reads),
                      static_cast<unsigned long long>(card_ptr->screen_writes));
        s += buf;
    }
    {
        s += "maple frames by recipient:";
        for (unsigned i = 0; i < 256; ++i)
            if (maple.frames_by_recipient[i]) {
                std::snprintf(buf, sizeof buf, " %02x:%llu", i,
                              static_cast<unsigned long long>(maple.frames_by_recipient[i]));
                s += buf;
            }
        s += "\nmaple frames by command:";
        for (unsigned i = 0; i < 256; ++i)
            if (maple.frames_by_command[i]) {
                std::snprintf(buf, sizeof buf, " %02x:%llu", i,
                              static_cast<unsigned long long>(maple.frames_by_command[i]));
                s += buf;
            }
        s += "\n";
    }
    std::snprintf(buf, sizeof buf,
                  "maple: %llu transfers, %llu frames, %llu to empty ports, %llu pad polls\n",
                  static_cast<unsigned long long>(maple.transfers),
                  static_cast<unsigned long long>(maple.frames),
                  static_cast<unsigned long long>(maple.no_device),
                  static_cast<unsigned long long>(pad_ptr->condition_reads));
    s += buf;
    std::snprintf(buf, sizeof buf,
                  "ch2 DMA: %llu transfers (%llu TA bytes, %llu texture bytes, %llu refused), "
                  "%llu sort-DMA starts, %llu manual DMAC transfers\n",
                  static_cast<unsigned long long>(sb.ch2_transfers),
                  static_cast<unsigned long long>(sb.ch2_ta_bytes),
                  static_cast<unsigned long long>(sb.ch2_texture_bytes),
                  static_cast<unsigned long long>(sb.ch2_errors),
                  static_cast<unsigned long long>(sb.sort_dma_starts),
                  static_cast<unsigned long long>(dmac.manual_transfers));
    s += buf;
    if (sb.ch2_errors) {
        for (const auto* r : {&sb.first_refused, &sb.last_refused}) {
            std::snprintf(buf, sizeof buf,
                          "  %s refused: DMAOR 0x%08x SAR2 0x%08x C2DSTAT 0x%08x C2DLEN 0x%x\n",
                          r == &sb.first_refused ? "first" : "last", r->dmaor, r->src, r->dst,
                          r->len);
            s += buf;
        }
    }
    // Image integrity: code or data of the executable rewritten at run time. Katana patches a few
    // pool words; anything larger is a stray write worth chasing.
    {
        const std::uint8_t* ram = sys.memory.ram();
        const std::uint32_t off = image_base & (dream::mem::DcMemory::kRamSize - 1);
        std::vector<std::pair<std::uint32_t, std::uint32_t>> ranges;
        for (std::size_t i = 0; i < image.size(); ++i) {
            if (ram[off + i] == static_cast<std::uint8_t>(image[i]))
                continue;
            if (!ranges.empty() && ranges.back().second + 8 >= i)
                ranges.back().second = static_cast<std::uint32_t>(i);
            else
                ranges.push_back({static_cast<std::uint32_t>(i), static_cast<std::uint32_t>(i)});
        }
        std::snprintf(buf, sizeof buf, "image bytes changed in RAM: %zu range(s)\n", ranges.size());
        s += buf;
        for (std::size_t k = 0; k < ranges.size() && k < 24; ++k) {
            std::snprintf(buf, sizeof buf, "  0x%08x..0x%08x (%u bytes)\n",
                          image_base + ranges[k].first, image_base + ranges[k].second + 1,
                          ranges[k].second - ranges[k].first + 1);
            s += buf;
        }
    }
    std::snprintf(
        buf, sizeof buf, "G2 DMA: %llu transfers (%llu bytes, %llu to sound RAM), %llu refused\n",
        static_cast<unsigned long long>(g2.transfers), static_cast<unsigned long long>(g2.bytes),
        static_cast<unsigned long long>(g2.to_aica_ram),
        static_cast<unsigned long long>(g2.refused));
    s += buf;
    std::snprintf(
        buf, sizeof buf,
        "AICA: arm7 %s at pc 0x%08x, %llu samples, %llu ARM instructions, %llu FIQs, "
        "%llu SWIs, %llu undefined, %llu timer irqs, %llu SH-4 irq raises, %llu channel "
        "writes, %llu dsp writes; mixer: %llu key-ons, %u channels active, %llu of %llu "
        "samples non-zero, dsp %s; SCPU sh4->arm %llu, arm->sh4 %llu; reg writes sh4 %llu "
        "arm %llu\n",
        aica.arm.enabled() ? "running" : "held", aica.arm.next_pc(),
        static_cast<unsigned long long>(aica.samples),
        static_cast<unsigned long long>(aica.arm.instructions),
        static_cast<unsigned long long>(aica.arm.fiqs),
        static_cast<unsigned long long>(aica.arm.swis),
        static_cast<unsigned long long>(aica.arm.undefined_ops),
        static_cast<unsigned long long>(aica.timer_irqs),
        static_cast<unsigned long long>(aica.sh4_irq_raises),
        static_cast<unsigned long long>(aica.channel_writes),
        static_cast<unsigned long long>(aica.dsp_writes),
        static_cast<unsigned long long>(aica.mixer.key_ons), aica.mixer.active_channels(),
        static_cast<unsigned long long>(aica.mixer.nonzero_samples),
        static_cast<unsigned long long>(aica.mixer.samples),
        aica.mixer.dsp_running() ? "running" : "stopped",
        static_cast<unsigned long long>(aica.scpu_to_arm),
        static_cast<unsigned long long>(aica.scpu_to_sh4),
        static_cast<unsigned long long>(aica.sh4_side_reg_writes),
        static_cast<unsigned long long>(aica.arm_side_reg_writes));
    s += buf;
    std::snprintf(
        buf, sizeof buf,
        "holly: ISTNRM %08x ISTEXT %08x IML2NRM %08x IML4NRM %08x IML6NRM %08x IML2EXT %08x "
        "IML4EXT %08x IML6EXT %08x; GD-ROM DMA irq %s\n",
        sys.memory.read32(0xA05F6900u), sys.memory.read32(0xA05F6904u),
        sys.memory.read32(0xA05F6910u), sys.memory.read32(0xA05F6920u),
        sys.memory.read32(0xA05F6930u), sys.memory.read32(0xA05F6914u),
        sys.memory.read32(0xA05F6924u), sys.memory.read32(0xA05F6934u),
        sys.holly.raised(dream::holly::Irq::GdromDma) ? "raised" : "clear");
    s += buf;
    std::snprintf(buf, sizeof buf, "untranslated call targets: %llu\n",
                  static_cast<unsigned long long>(sys.untranslated.total()));
    s += buf;
    s += sys.untranslated.format();
    for (const auto& [target, from] : sys.untranslated_sites) {
        std::snprintf(buf, sizeof buf, "  0x%08x called from 0x%08x\n", target, from);
        s += buf;
    }
    // For each untranslated target, look for the code the game placed there inside the executable
    // image: a match means a run-time copy the TOML's [[relocations]] should describe.
    for (const auto& rec : sys.untranslated.records()) {
        const std::uint32_t phys = rec.addr & 0x1FFFFFFFu;
        if ((phys & 0x1C000000u) != 0x0C000000u)
            continue;
        const std::uint8_t* ram = sys.memory.ram() + (phys & (dream::mem::DcMemory::kRamSize - 1));
        std::size_t best_len = 0, best_off = 0;
        for (std::size_t off = 0; off + 32 <= image.size(); off += 2) {
            if (std::memcmp(image.data() + off, ram, 32) != 0)
                continue;
            std::size_t len = 32;
            while (off + len < image.size() &&
                   ram + len < sys.memory.ram() + dream::mem::DcMemory::kRamSize &&
                   image[off + len] == static_cast<char>(ram[len]))
                ++len;
            if (len > best_len) {
                best_len = len;
                best_off = off;
            }
        }
        if (best_len) {
            // Matching the image at the address it already lives at is the code matching itself,
            // not a copy of it. Saying "relocation source = X, dest = X" invites an entry that
            // describes a move that never happened; what this address actually wants is a
            // [functions] extra seed, which suggest_entries writes.
            const auto found_at = static_cast<std::uint32_t>(image_base + best_off);
            if (found_at == rec.addr)
                std::snprintf(buf, sizeof buf,
                              "  0x%08x: in the image, %zu bytes of it, but discovery never "
                              "reached it (add to [functions] extra)\n",
                              rec.addr, best_len);
            else
                std::snprintf(buf, sizeof buf,
                              "  0x%08x: bytes match the image at 0x%08x for %zu bytes (relocation "
                              "source = 0x%08x, dest = 0x%08x)\n",
                              rec.addr, found_at, best_len, found_at, rec.addr);
            s += buf;
        }
    }
    std::snprintf(buf, sizeof buf, "unmapped memory accesses: %llu\n",
                  static_cast<unsigned long long>(sys.memory.faults().total()));
    s += buf;
    s += sys.memory.faults().format();
    return s;
}

// The config lines this run earned: every call target that had no translation and lies inside the
// executable's own range. Those are not relocations and not run-time-generated code; they are
// addresses discovery simply did not reach, and the TOML's [functions] extra list is how you tell
// it to start there.
//
// This closes the loop the tool otherwise leaves open. Everything needed was already in the report
// and the only way to act on it was to read an address off the screen, hand-edit the TOML and
// rebuild, once per address, which is most of what bringing a new title up consists of.
//
// A target whose bytes appear elsewhere in the image is a copy and belongs in [[relocations]], so
// it is left to suggest_relocations. A target at the same address it was copied from is not a copy
// at all, however much it looks like one: the match is the code matching itself.
std::string suggest_entries(dream::System& sys, std::uint32_t image_base, std::size_t image_size,
                            const std::vector<std::uint32_t>& known) {
    std::vector<std::pair<std::uint32_t, std::uint64_t>> misses;
    for (const auto& rec : sys.untranslated.records()) {
        const std::uint32_t link = (rec.addr & 0x1FFFFFFFu) | 0x0C000000u;
        if (link < image_base || link >= image_base + image_size)
            continue;
        // Already a seed and still untranslated means something else is wrong, and repeating it
        // here would send the reader round the same loop a second time.
        bool already = false;
        for (std::uint32_t e : known)
            already = already || ((e & 0x1FFFFFFFu) | 0x0C000000u) == link;
        if (!already)
            misses.push_back({link, rec.count});
    }
    if (misses.empty())
        return {};
    std::sort(misses.begin(), misses.end());
    std::string s =
        "# Call targets this run reached that the translator had not found. Paste into the game's\n"
        "# TOML, rebuild, and run again: each one seeds discovery, which usually finds more than\n"
        "# the one function. Addresses are in link space, which is what [functions] expects.\n"
        "[functions]\n";
    char buf[160];
    for (std::size_t i = 0; i < misses.size(); ++i) {
        const char* lead = i == 0 ? "extra = [" : "         ";
        const char* tail = i + 1 == misses.size() ? "]" : ",";
        std::snprintf(buf, sizeof buf, "%s0x%08X%s  # called %llu time%s\n", lead, misses[i].first,
                      tail, static_cast<unsigned long long>(misses[i].second),
                      misses[i].second == 1 ? "" : "s");
        s += buf;
    }
    return s;
}

// Runs of RAM below the load address that reproduce image bytes are code the program copied at run
// time (Katana's stub moves its interrupt trampoline and vector handlers there). Each run is a
// [[relocations]] entry for the TOML; the translator then emits a unit for it.
std::string suggest_relocations(dream::System& sys, const std::vector<char>& image,
                                std::uint32_t image_base, std::uint32_t load_address,
                                const std::vector<std::uint8_t>& ipbin,
                                const std::vector<dream::translator::Relocation>& known) {
    std::string s;
    const std::uint8_t* ram = sys.memory.ram();
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>>
        index;  // 16-byte window -> image offsets
    auto key = [](const void* p) {
        std::uint64_t a, b;
        std::memcpy(&a, p, 8);
        std::memcpy(&b, static_cast<const char*>(p) + 8, 8);
        return a * 0x9E3779B97F4A7C15ull ^ (b + 0x632BE59BD9B4E019ull);
    };
    for (std::size_t off = 0; off + 16 <= image.size(); off += 4) {
        // Skip uniform windows (zero fill, 0xFF fill, repeated words): they match everywhere.
        bool uniform = true;
        for (std::size_t k = 4; k < 16 && uniform; k += 4)
            uniform = std::memcmp(image.data() + off, image.data() + off + k, 4) == 0;
        if (uniform)
            continue;
        index[key(image.data() + off)].push_back(static_cast<std::uint32_t>(off));
    }
    const std::uint32_t lo = 0, hi = std::min<std::uint32_t>(load_address & 0xFFFFFFu, 0x10000u);
    std::uint32_t a = lo;
    char buf[512];
    while (a + 16 <= hi) {
        auto it = index.find(key(ram + a));
        std::size_t best_len = 0, best_off = 0;
        if (it != index.end()) {
            for (std::uint32_t off : it->second) {
                std::size_t len = 0;
                while (a + len < hi && off + len < image.size() &&
                       ram[a + len] == static_cast<std::uint8_t>(image[off + len]))
                    ++len;
                if (len > best_len) {
                    best_len = len;
                    best_off = off;
                }
            }
        }
        // IP.BIN was loaded from the disc into 0x8C008000..; bytes still equal to that load are not
        // copies the program made.
        const bool still_ipbin = a >= 0x8000 && a + best_len <= 0x8000 + ipbin.size() && best_len &&
                                 std::memcmp(ram + a, ipbin.data() + (a - 0x8000), best_len) == 0;
        // A region the config already describes is one the translator already handled: repeating
        // it would have the reader paste a duplicate entry, which is worse than saying nothing.
        // Containment rather than equality, because the run sees the copy's real extent while the
        // config may describe a larger region it sits inside.
        const std::uint32_t dest_addr = 0x8C000000u + a;
        bool described = false;
        for (const auto& k : known)
            described = described || (dest_addr >= k.dest && dest_addr < k.dest + k.size);
        if (best_len >= 48 && !still_ipbin && !described) {
            std::snprintf(buf, sizeof buf,
                          "  [[relocations]]  # RAM 0x%08x reproduces image 0x%08x for %zu bytes\n "
                          " source = 0x%08X\n  size = 0x%zX\n  dest = 0x%08X\n",
                          0x8C000000u + a, static_cast<std::uint32_t>(image_base + best_off),
                          best_len, static_cast<std::uint32_t>(image_base + best_off),
                          (best_len + 3) & ~std::size_t{3}, 0x8C000000u + a);
            s += buf;
            a += static_cast<std::uint32_t>(best_len & ~std::size_t{3});
        } else {
            a += 4;
        }
    }
    return s;
}

}  // namespace

// Every flag, grouped by what someone is trying to do. The old usage line named eight of them and
// the other twenty were findable only by reading this file, which is how a capture flag that
// already existed went unused for a week.
void usage(const char* argv0, std::FILE* out) {
    std::fprintf(
        out,
        "usage: %s --config GAME.toml [options]\n"
        "\n"
        "Runs a recompiled title. Without --window it runs headless and prints a report, which is\n"
        "usually the faster way to find out what happened.\n"
        "\n"
        "Required:\n"
        "  --config FILE          the game's TOML (games/<id>/<id>.toml)\n"
        "\n"
        "Playing:\n"
        "  --window               open a window and play; implies sound\n"
        "  --display-aspect auto|4:3|16:9  follow original game setting (USA); explicit manual override\n"
        "  --adaptive-resolution  fit internal raster to drawable and game aspect (FHD ceiling)\n"
        "  --full-hd             experimental 1920x1080 internal target; preserves display aspect\n"
        "  --scale N              draw at N times the guest's 640x480 (1 to 4, default 1)\n"
        "  --fps                  start with the on-screen frame-rate counter showing\n"
        "  --present-mode M       vsync (default), mailbox or immediate. The default paces the\n"
        "                         whole run to the panel, so --unthrottled with a window measures\n"
        "                         the refresh rate rather than the emulator.\n"
        "  --bindings FILE        controller bindings; the default is one file per user, shared\n"
        "                         by every title. F1 (or a pad's select button) opens the screen\n"
        "                         that edits them, and writes them back here.\n"
        "  --vmu FILE             a 128 KB memory-card image; writes are saved back to it.\n"
        "  --load-state N        restore save state slot 0 to 9 at the first safe CPU poll\n"
        "  --flash FILE           a 128 KB console flash image; without it one is synthesised\n"
        "                         Created, blank and formatted, if the path does not exist. A "
        "file\n"
        "                         that is not a card is refused, never overwritten.\n"
        "  --no-create-vmu        fail instead of creating a missing card\n"
        "  --unthrottled          run as fast as the host can rather than at the guest's clock\n"
        "  --no-audio / --audio   force sound off, or on for a headless run\n"
        "\n"
        "In the window: arrows move, PageUp/PageDown are Knowledge/Murfy, Z X A S are A B X Y, Q and W\n"
        "are the triggers, Return is start, F10 toggles FPS, F11 captures the frame, F12 writes\n"
        "a screenshot, escape quits.\n"
        "\n"
        "How long to run:\n"
        "  --max-frames N         stop after N guest frames. Without it, and without\n"
        "                         --max-seconds or --stop-on-ta, the run continues until you quit\n"
        "                         or it faults.\n"
        "  --max-seconds S        stop after S seconds of guest time\n"
        "  --stop-on-ta           stop at the first display-list write\n"
        "\n"
        "Reproducing a run:\n"
        "  --rtc-seed N           fix the console clock so two runs do the same thing\n"
        "  --press B@F[,B@F...]   hold a button for 8 frames from frame F (a b c x y z start\n"
        "                         up down left right), to get past screens that wait for input\n"
        "\n"
        "Reporting what happened:\n"
        "  --report FILE          write the end-of-run report to a file as well as stdout\n"
        "  --suggest-config FILE  write the TOML this run earned: the call targets discovery\n"
        "                         never reached, and the regions the program copied and ran\n"
        "                         elsewhere. Paste into the game's config and rebuild.\n"
        "  --dump-ta FILE         capture a render's display list; without --dump-ta-frame or\n"
        "                         --dump-ta-at-frame it writes the first 64 as FILE.000, .001, "
        "...\n"
        "  --dump-ta-frame N      capture the Nth render only\n"
        "  --dump-ta-at-frame N   capture the first render at or after guest frame N\n"
        "  --dump-vram FILE       video memory and the PVR registers from the same instant\n"
        "  --dump-aram FILE       the 2 MB of sound RAM at the stop\n"
        "  --dump FILE            a memory range at the stop\n"
        "  --screenshot-at N      write a screenshot at the Nth presented frame (F12 by hand)\n"
        "  --capture-at N         write a full frame capture at the Nth (F11 by hand)\n"
        "  --wav FILE             record the audio as 16-bit stereo 44.1 kHz\n"
        "  --sample N             sample the CPU every N cycles (--sample-file FILE)\n"
        "\n"
        "Finding where two runs diverged (docs/differential-harness.md):\n"
        "  --write-hash FILE      a rolling hash of every guest write, one line per frame\n"
        "  --write-log FILE       every store in a window of the write sequence, with call sites\n"
        "  --write-log-range F:N  which window: N stores from the Fth\n"
        "  --mask-segment         ignore pointer segment bits when hashing and logging\n"
        "\n"
        "Development build only:\n"
        "  --interpret            run everything through the interpreter\n"
        "  --replay               check each translated call against the interpreter\n"
        "  --replay-self-check    check the replay harness against itself\n"
        "  --replay-only ADDR     restrict the replay check to one function\n"
        "  --validation           turn on Vulkan validation layers\n"
        "  --framebuffer-writeback  write rendered frames back into video memory\n",
        argv0);
}

#if defined(RAY2DREAM_MULTI_REGION) || defined(RAY2DREAM_CRANELIFT)
#include <string_view>
#include "realtime_pacer.hpp"
#endif
#ifdef RAY2DREAM_DIRECT_BOOT
#include "direct_boot.hpp"
#endif
#ifdef RAY2DREAM_MULTI_REGION
namespace dream::sh4 { bool select_ray2dream_region(std::string_view product); }
#endif
#ifdef RAY2DREAM_CRANELIFT
#include "boot_probe.h"
#endif
int main(int argc, char** argv) {
#ifdef RAY2DREAM_CRANELIFT
    // Fixed built-in test only; never accepts external bytes or a replacement game image.
    const bool synthetic_ta=argc==2&&!std::strcmp(argv[1],"--self-test-ta");
    const bool synthetic_budget=argc==2&&!std::strcmp(argv[1],"--self-test-budget");
    const bool synthetic_runtime=synthetic_ta||synthetic_budget||(argc==2&&!std::strcmp(argv[1],"--self-test-runtime"));
    if(synthetic_runtime)argc=1;
    // The graphical session is interactive; the diagnostic headless path
    // remains bounded unless the caller explicitly requests a larger budget.
    size_t native_slice_limit=0;
    bool native_slice_limit_set=false;
    bool diagnose_boot=false,profile_native=false,reference_lookup=false;
#endif
    std::string config, report, sample_file, dump;
    std::filesystem::path state_dir="savestates";
    unsigned state_slot=0; int state_request=0; bool fast_forward=false;
    std::function<void()> reset_audio;
#ifdef RAY2DREAM_DIRECT_BOOT
    std::string original_disc;
    bool check_disc=false, direct_headless=false;
#endif
    bool stop_on_ta = false;
    // No limit unless one is asked for. A run that stops on its own after a number of frames
    // nobody chose is indistinguishable from a crash, and the flag is right there for the runs
    // that do want bounding: every headless check in this repository passes it explicitly.
    std::uint64_t max_frames = 0, max_seconds = 0, sample_every = 0;
    bool interpret_all = false;  // dev builds: run everything through the interpreter
    std::string wav;             // --wav FILE: record the AICA output (16-bit stereo 44.1 kHz)
    std::string dump_aram;       // --dump-aram FILE: write the 2 MB of sound RAM at the stop
    std::string dump_ta;         // --dump-ta FILE: write one render's TA parameter stream
    // --no-create-vmu: fail rather than make a card when --vmu names nothing. For a scripted run
    // that should not be quietly writing files.
    bool no_create_vmu = false;
    // --screenshot-presented: capture what reached the screen rather than the game's own
    // pixels. For looking at the display path -- overlays, letterboxing, the resolve.
    bool shot_presented = false;
#ifdef DREAM_WITH_RENDERER
    // --present-mode: vsync paces the run to the panel, which is right for playing and wrong for
    // measuring. Nothing about the guest changes either way.
    auto present_mode = dream::render::vk::Window::PresentMode::Fifo;
#endif
    // --bindings FILE: where the controller layout is read from and written back to. Unset means
    // the host's per-user settings directory, so one layout follows the player across every title.
    std::string bindings_file;
    bool bindings_file_set = false;
    std::string flash_dump;           // --dump-flash FILE: write the flash out at the stop, so a
                                      // synthesised one can be compared against a reference.
    std::string flash_image;          // --flash FILE: a 128 KB console flash image. The runtime
                                      // synthesises one when this is absent, which is enough for
                                      // some titles and not others: a title that reads the user's
                                      // settings out of the flash user partition may refuse to
                                      // start on a synthetic one.
    std::string vmu;                  // --vmu FILE: a 128 KB memory-card image in the standard
                                      // layout, as any Dreamcast tool or emulator writes. Writes
                                      // go back to the file. Never committed: owner data.
    std::string dump_vram;            // --dump-vram FILE: video memory and the PVR registers, so
                                      // the renderer's tools can decode a capture's textures
    std::uint64_t dump_ta_frame = 0;  // --dump-ta-frame N: which render to capture (default: the
                                      // first with more than a token amount of geometry)
    // --dump-ta-at-frame N: the first render at or after guest frame N. A visual fault is noticed
    // at a moment in the run, and the render index for that moment is not stable between runs.
    std::uint64_t dump_ta_at_frame = 0;
    // --press BUTTON@FRAME[,BUTTON@FRAME...]: hold a controller button for 8 frames from that
    // frame, so a headless run can get past "press start" screens. Names: a b c x y z start up
    // down left right.
    std::string presses;
    // --window: open a window and play. Without it the run is headless exactly as before.
    // --scale N draws the geometry at N times the guest's resolution; the frame is resampled back
    // into the guest's framebuffer, so the guest never learns its screen changed size.
    bool window_mode = false, validation = false, unthrottled = false, writeback = false;
    // --fps: start with the on-screen counter showing. F10 toggles it either way; this only
    // decides where it starts, so a run nobody is sitting at still records the figure.
    bool start_with_fps = false;
    bool widescreen_output = false, aspect_auto = true, full_hd = false, adaptive_resolution = false;
    // --suggest-config FILE: the TOML this run earned, ready to paste into the game's config.
    std::string suggest_config;
    std::uint64_t screenshot_at = 0, capture_at = 0;
    unsigned scale = 1;
    // --rtc-seed N: a fixed console clock, so two runs of the same build do the same thing and can
    // be compared. Any non-zero value will do; the number itself only changes the date a title
    // shows.
    std::uint64_t rtc_seed = 0;
    // --write-hash FILE: one line per frame with a rolling hash of every guest memory write. Two
    // runs that agree line for line did the same thing; the first line that differs is the frame
    // the divergence began (docs/differential-harness.md).
    std::string write_hash;
    // --write-log FILE and --write-log-range FROM:COUNT: every guest store in that window of the
    // write sequence, with the call site. Diff two runs' logs to name the store that differs.
    std::string write_log;
    std::uint64_t log_from = 0, log_count = 0;
    // --mask-segment: ignore the segment bits of stored pointers when hashing and logging, so a
    // return address pushed from P1 in one run and P2 in the other does not read as a divergence.
    bool mask_segment = false;
    // --audio plays the AICA's output through the host's sound device. On by default with a window,
    // since a player expects sound; --no-audio turns it off for a run that is only being measured,
    // where a device that consumes at its own rate would pace the guest.
    bool audio = false, no_audio = false;
    // --replay compares each guest function against the interpreter with the same inputs: the
    // function runs, memory is put back, the interpreter runs it again, and the two exits are
    // compared. Needs a build translated with --replay-hooks. --replay-only limits it to named
    // functions, because comparing every call is slow.
    bool replay_all = false, replay_self_check = false;
    std::string replay_only;
    for (int i = 1; i < argc; ++i) {
#ifdef RAY2DREAM_DIRECT_BOOT
#ifdef RAY2DREAM_CRANELIFT
        if (!std::strcmp(argv[i],"--native-slices") && i+1<argc){
            std::string_view value=argv[++i];size_t n=0;
            for(char c:value){
                if(c<'0'||c>'9'||n>100000){std::fprintf(stderr,"--native-slices requires 1..1000000\n");return 2;}
                n=n*10+size_t(c-'0');
            }
            if(!n||n>1000000){std::fprintf(stderr,"--native-slices requires 1..1000000\n");return 2;}
            native_slice_limit=n;native_slice_limit_set=true;
        } else if(!std::strcmp(argv[i],"--diagnose-boot")) diagnose_boot=true;
        else if(!std::strcmp(argv[i],"--profile-native")) profile_native=true;
        else if(!std::strcmp(argv[i],"--native-lookup-reference")) reference_lookup=true;
        else
#endif
        if (!std::strcmp(argv[i], "--disc") && i+1<argc) original_disc=argv[++i];
        else if (!std::strcmp(argv[i], "--check-disc")) check_disc=true;
        else if (!std::strcmp(argv[i], "--headless")) direct_headless=true;
        else
#endif
        if (!std::strcmp(argv[i], "--config") && i + 1 < argc)
            config = argv[++i];
        else if (!std::strcmp(argv[i], "--report") && i + 1 < argc)
            report = argv[++i];
        else if (!std::strcmp(argv[i], "--stop-on-ta"))
            stop_on_ta = true;
        else if (!std::strcmp(argv[i], "--max-frames") && i + 1 < argc)
            max_frames = std::strtoull(argv[++i], nullptr, 0);
        else if (!std::strcmp(argv[i], "--dump") && i + 1 < argc)
            dump = argv[++i];
        else if (!std::strcmp(argv[i], "--sample-file") && i + 1 < argc)
            sample_file = argv[++i];
        else if (!std::strcmp(argv[i], "--sample") && i + 1 < argc)
            sample_every = std::strtoull(argv[++i], nullptr, 0);
        else if (!std::strcmp(argv[i], "--interpret"))
            interpret_all = true;
        else if (!std::strcmp(argv[i], "--wav") && i + 1 < argc)
            wav = argv[++i];
        else if (!std::strcmp(argv[i], "--dump-aram") && i + 1 < argc)
            dump_aram = argv[++i];
        else if (!std::strcmp(argv[i], "--dump-ta") && i + 1 < argc)
            dump_ta = argv[++i];
        else if (!std::strcmp(argv[i], "--dump-vram") && i + 1 < argc)
            dump_vram = argv[++i];
        else if (!std::strcmp(argv[i], "--no-create-vmu"))
            no_create_vmu = true;
        else if (!std::strcmp(argv[i], "--screenshot-presented"))
            shot_presented = true;
        else if (!std::strcmp(argv[i], "--present-mode") && i + 1 < argc) {
            const char* m = argv[++i];
#ifdef DREAM_WITH_RENDERER
            using PM = dream::render::vk::Window::PresentMode;
            if (!std::strcmp(m, "mailbox"))
                present_mode = PM::Mailbox;
            else if (!std::strcmp(m, "immediate"))
                present_mode = PM::Immediate;
            else if (!std::strcmp(m, "vsync") || !std::strcmp(m, "fifo"))
                present_mode = PM::Fifo;
            else {
                std::fprintf(stderr, "unknown present mode %s: vsync, mailbox or immediate\n", m);
                return 2;
            }
#else
            (void)m;
            std::fprintf(stderr, "--present-mode requires the Vulkan renderer\n");
            return 2;
#endif
        } else if (!std::strcmp(argv[i], "--bindings") && i + 1 < argc) {
            bindings_file = argv[++i];
            bindings_file_set = true;
        } else if (!std::strcmp(argv[i], "--flash") && i + 1 < argc) {
            flash_image = argv[++i];
        } else if (!std::strcmp(argv[i], "--dump-flash") && i + 1 < argc) {
            flash_dump = argv[++i];
        } else if (!std::strcmp(argv[i], "--vmu") && i + 1 < argc)
            vmu = argv[++i];
        else if (!std::strcmp(argv[i], "--dump-ta-frame") && i + 1 < argc)
            dump_ta_frame = std::strtoull(argv[++i], nullptr, 0);
        else if (!std::strcmp(argv[i], "--dump-ta-at-frame") && i + 1 < argc)
            dump_ta_at_frame = std::strtoull(argv[++i], nullptr, 0);
        else if (!std::strcmp(argv[i], "--press") && i + 1 < argc)
            presses = argv[++i];
        else if (!std::strcmp(argv[i], "--max-seconds") && i + 1 < argc)
            max_seconds = std::strtoull(argv[++i], nullptr, 0);
        else if (!std::strcmp(argv[i], "--window"))
            window_mode = true;
        else if (!std::strcmp(argv[i], "--validation"))
            validation = true;
        else if (!std::strcmp(argv[i], "--unthrottled"))
            unthrottled = true;
        else if (!std::strcmp(argv[i], "--framebuffer-writeback"))
            writeback = true;
        else if (!std::strcmp(argv[i], "--fps"))
            start_with_fps = true;
        else if (!std::strcmp(argv[i], "--suggest-config") && i + 1 < argc)
            suggest_config = argv[++i];
        else if (!std::strcmp(argv[i], "--screenshot-at") && i + 1 < argc)
            screenshot_at = std::strtoull(argv[++i], nullptr, 0);
        else if (!std::strcmp(argv[i], "--capture-at") && i + 1 < argc)
            capture_at = std::strtoull(argv[++i], nullptr, 0);
        else if (!std::strcmp(argv[i], "--rtc-seed") && i + 1 < argc)
            rtc_seed = std::strtoull(argv[++i], nullptr, 0);
        else if (!std::strcmp(argv[i], "--write-hash") && i + 1 < argc)
            write_hash = argv[++i];
        else if (!std::strcmp(argv[i], "--write-log") && i + 1 < argc)
            write_log = argv[++i];
        else if (!std::strcmp(argv[i], "--mask-segment"))
            mask_segment = true;
        else if (!std::strcmp(argv[i], "--audio"))
            audio = true;
        else if (!std::strcmp(argv[i], "--no-audio"))
            no_audio = true;
        else if (!std::strcmp(argv[i], "--replay"))
            replay_all = true;
        else if (!std::strcmp(argv[i], "--replay-self-check"))
            replay_self_check = true;
        else if (!std::strcmp(argv[i], "--replay-only") && i + 1 < argc)
            replay_only = argv[++i];
        else if (!std::strcmp(argv[i], "--write-log-range") && i + 1 < argc) {
            const char* spec = argv[++i];
            log_from = std::strtoull(spec, nullptr, 0);
            if (const char* colon = std::strchr(spec, ':'))
                log_count = std::strtoull(colon + 1, nullptr, 0);
        } else if (!std::strcmp(argv[i], "--load-state") && i + 1 < argc) {
            const std::string slot=argv[++i];
            if(slot.size()!=1 || slot[0]<'0' || slot[0]>'9') { std::fprintf(stderr,"--load-state needs a slot from 0 to 9\n"); return 2; }
            state_slot=static_cast<unsigned>(slot[0]-'0');state_request=2;
        } else if (!std::strcmp(argv[i], "--display-aspect") && i + 1 < argc) {
            const std::string aspect = argv[++i];
            if (aspect != "auto" && aspect != "4:3" && aspect != "16:9") { std::fprintf(stderr,"--display-aspect must be auto, 4:3 or 16:9\n"); return 2; }
            aspect_auto = aspect == "auto";
            widescreen_output = aspect == "16:9";
        } else if (!std::strcmp(argv[i], "--adaptive-resolution"))
            adaptive_resolution = true;
        else if (!std::strcmp(argv[i], "--full-hd"))
            full_hd = true;
        else if (!std::strcmp(argv[i], "--scale") && i + 1 < argc)
            scale = static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 0));
        else if (!std::strcmp(argv[i], "--help") || !std::strcmp(argv[i], "-h")) {
#ifdef RAY2DREAM_DIRECT_BOOT
#ifdef RAY2DREAM_CRANELIFT
            std::puts("Ray2Dream Cranelift: experimental, verified original CHD required.\n"
                      "  --disc FILE   select original CHD\n"
                      "  --check-disc  verify and identify only\n"
                      "  --headless    run without a Vulkan window\n"
                      "  --self-test-runtime  built-in synthetic device integration test\n"
                      "  --self-test-ta       built-in PowerVR FIFO stop integration test\n"
                      "  --self-test-budget   built-in bounded dispatcher integration test\n"
                      "  --native-slices N    diagnostic limit (1..1000000; headless default 256)\n"
                      "  --diagnose-boot      headless first-TA test, in-memory VMU, separate log\n"
                      "  --max-frames N / --max-seconds S / --stop-on-ta\n"
                      "  --profile-native  sample native block host timings (opt-in)\n"
                      "  --native-lookup-reference  use original tree lookup for A/B benchmark\n"
                      "  --report FILE  diagnostic report\n"
                      "  --vmu FILE     explicitly choose a memory card\n"
                      "Save states, legacy --config, interpreter and replay are unavailable.\n"
#ifdef DREAM_WITH_RENDERER
                      "Vulkan/SDL3 frontend compiled in; real-game output not yet validated."
#else
                      "Headless build: use --headless to run, or --check-disc to verify."
#endif
            );
            return 0;
#else
            std::puts("Ray2Dream: launch without arguments to detect a CHD beside the executable.\n"
                      "  --disc FILE   select original CHD\n  --check-disc   verify and identify only\n  --headless     direct boot without Vulkan window");
#endif
#endif
            usage(argv[0], stdout);
            return 0;
        } else {
            std::fprintf(stderr, "unknown option: %s\n\n", argv[i]);
            usage(argv[0], stderr);
            return 2;
        }
    }
#ifdef RAY2DREAM_DIRECT_BOOT
    const bool direct=config.empty();
#ifdef RAY2DREAM_CRANELIFT
    if(!direct||interpret_all||replay_all||replay_self_check||!replay_only.empty()||state_request||
       std::getenv("RAY2DREAM_STATE_SAVE_AT")||std::getenv("RAY2DREAM_STATE_LOAD_AT")){
        std::fprintf(stderr,"Experimental Cranelift boot requires a verified original CHD; legacy config, replay, interpreter and save-state options are disabled\n");
        return 2;
    }
#endif
    if (!direct && (!original_disc.empty() || check_disc || direct_headless)) {
        std::fprintf(stderr,"--config cannot be combined with direct boot options\n");return 2;
    }
    if (direct) window_mode=!direct_headless && !check_disc;
#ifdef RAY2DREAM_CRANELIFT
    if(synthetic_runtime){window_mode=false;no_audio=true;rtc_seed=1;stop_on_ta=synthetic_ta;}
    if(diagnose_boot){
        if(check_disc||!vmu.empty()||no_create_vmu||bindings_file_set){
            std::fprintf(stderr,"--diagnose-boot cannot use --check-disc, --vmu, --no-create-vmu or --bindings\n");return 2;
        }
        window_mode=false;no_audio=true;audio=false;stop_on_ta=true;
        if(!rtc_seed)rtc_seed=1;
    }
    if(!native_slice_limit_set&&!window_mode)native_slice_limit=256;
    if(synthetic_budget)native_slice_limit=2;
#endif
#else
    if (config.empty()) {
        std::fprintf(stderr, "--config is required\n");
        return 2;
    }
#endif
    if (scale < 1 || scale > 4) {
        std::fprintf(stderr, "--scale must be 1 to 4\n");
        return 2;
    }
#ifndef DREAM_WITH_RENDERER
    if (window_mode) {
        std::fprintf(stderr,
                     "this build has no renderer: configure with -DDREAM_RENDERER=ON and make sure "
                     "Vulkan, SDL3 and glslc are found\n");
        return 2;
    }
    (void)validation;
    (void)unthrottled;
    (void)writeback;
#endif
    dream::translator::GameConfig cfg;
    std::string err;
    std::unique_ptr<dream::gdrom::Disc> disc;
    std::vector<char> bytes;
#ifdef RAY2DREAM_CRANELIFT
    if(synthetic_runtime){
        cfg.id="cranelift_synthetic";cfg.product="SYNTHETIC";cfg.region="USA";
        cfg.title="Synthetic runtime fixture";cfg.load_address=cfg.entry=0x8c010000;
        cfg.link_address=0x0c010000;
        const auto append=[&](uint16_t word){
            bytes.push_back(char(word&0xff));bytes.push_back(char(word>>8));
        };
        if(synthetic_budget){
            // BRA to its own address, with NOP delay slot.
            append(0xaffe);append(0x0009);
        }else if(synthetic_ta){
            // Fixed independently authored test: eight 32-bit writes to the
            // real TA FIFO. The final store triggers the existing first-TA
            // stop callback. No subsequent guest instruction may execute.
            append(0xd109);append(0xe000);
            for(unsigned i=0;i<8;++i){append(0x2102);if(i!=7)append(0x7104);}
            append(0xe063);append(0x000b);append(0x0009);
            append(0x0000);append(0x1000); // aligned FIFO address literal at byte 40
        }else{
            // MOV.L @(1,PC),R1; MOV.L @R1,R0; RTS; NOP; PVR ID literal.
            for(uint16_t word:{0xd101,0x6012,0x000b,0x0009,0x8000,0x005f})append(word);
        }
    } else
#endif
#ifdef RAY2DREAM_DIRECT_BOOT
    if (direct) {
        try {
            namespace fs=std::filesystem;
            const auto directory=ray2dream::executable_dir();
            auto path=original_disc.empty()?ray2dream::find_chd(directory):fs::absolute(fs::u8path(original_disc));
            auto ext=path.extension().string();for(auto& c:ext)if(c>='A'&&c<='Z')c=static_cast<char>(c-'A'+'a');
            if(ext!=".chd" || !fs::is_regular_file(path))throw std::runtime_error("Original CHD file required");
            disc=dream::gdrom::open_disc(path,err);if(!disc)throw std::runtime_error(err);
            auto original=ray2dream::read_original(*disc);
            cfg=std::move(original.config);bytes=std::move(original.boot);cfg.disc_image=path;
            std::printf("Ray2Dream original CHD: %s (%s), IP.BIN and 1ST_READ.BIN SHA256 verified\n", original.region.c_str(),cfg.product.c_str());
            if(check_disc) {
#ifdef RAY2DREAM_MULTI_REGION
                if (!dream::sh4::select_ray2dream_region(cfg.product)) {
                    std::fprintf(stderr,"Unsupported Ray2Dream translation product: %s\n",cfg.product.c_str());return 2;
                }
#endif
                return 0;
            }
            const auto paths=ray2dream::storage_paths(directory);
            state_dir=paths.data/"savestates"/original.region;
#ifdef RAY2DREAM_CRANELIFT
            if(diagnose_boot){
                if(report.empty()){
                    auto report_dir=paths.config==directory?directory:paths.state;
                    fs::create_directories(report_dir);
                    report=(report_dir/"Ray2DreamCraneliftBoot.log").string();
                }
            }else{
#endif
            fs::create_directories(paths.config);fs::create_directories(paths.data/"saves");fs::create_directories(paths.state);
#ifdef RAY2DREAM_CRANELIFT
            // Do not touch the Test 56 VMU, controller preferences or report by default.
            if(vmu.empty())vmu=(paths.data/"saves"/(original.region+"-cranelift.vmu")).string();
            if(!bindings_file_set){bindings_file=((paths.config==directory?paths.state:paths.config)/"controller-bindings-cranelift.toml").string();bindings_file_set=true;}
            if(report.empty())report=((paths.config==directory?directory:paths.state)/"Ray2DreamCranelift.log").string();
#else
            if(vmu.empty())vmu=(paths.data/"saves"/(original.region+".vmu")).string();
            if(!bindings_file_set){bindings_file=((paths.config==directory?paths.state:paths.config)/"controller-bindings.toml").string();bindings_file_set=true;}
            if(report.empty())report=((paths.config==directory?directory:paths.state)/"Ray2Dream.log").string();
#endif
#ifdef RAY2DREAM_CRANELIFT
            }
#endif
        } catch(const std::exception& e){std::fprintf(stderr,"Ray2Dream: %s\n",e.what());return 2;}
    } else
#endif
    {
        if (!dream::translator::load_game_config(config, cfg, err)) {
            std::fprintf(stderr, "%s\n", err.c_str());return 2;
        }
#ifdef RAY2DREAM_MULTI_REGION
        if (!dream::sh4::select_ray2dream_region(cfg.product)) {
            std::fprintf(stderr,"Unsupported Ray2Dream translation product: %s\n",cfg.product.c_str());return 2;
        }
#endif
        if (cfg.disc_image) {
            disc=dream::gdrom::open_disc(*cfg.disc_image,err);
            if(!disc){std::fprintf(stderr,"disc: %s\n",err.c_str());return 2;}
        }
        std::ifstream in(cfg.binary_path,std::ios::binary);
        if(!in){std::fprintf(stderr,"cannot read %s\n",cfg.binary_path.string().c_str());return 2;}
        bytes.assign(std::istreambuf_iterator<char>(in),std::istreambuf_iterator<char>());
    }
#if defined(RAY2DREAM_DIRECT_BOOT) && defined(RAY2DREAM_MULTI_REGION)
    if (direct && !dream::sh4::select_ray2dream_region(cfg.product)) {
        std::fprintf(stderr, "Unsupported Ray2Dream translation product: %s\n", cfg.product.c_str());return 2;
    }
#endif

    if(const char* override_dir=std::getenv("RAY2DREAM_STATE_DIR")) state_dir=override_dir;
    dream::System sys;
    dream::hle::Bios bios(sys);
    bios.attach_disc(disc.get());
    // Load the flash before setup_boot: Bios::install() formats a synthetic one only when the
    // factory string is not already present, so an image loaded here is used as it stands.
    if (!flash_image.empty()) {
        std::ifstream f(flash_image, std::ios::binary);
        std::vector<char> raw((std::istreambuf_iterator<char>(f)),
                              std::istreambuf_iterator<char>());
        if (raw.size() != dream::hle::Flash::kSize) {
            std::fprintf(stderr, "--flash %s: expected %u bytes, got %zu\n", flash_image.c_str(),
                         dream::hle::Flash::kSize, raw.size());
            return 2;
        }
        std::memcpy(sys.memory.flash(), raw.data(), raw.size());
        std::printf("flash: loaded %s\n", flash_image.c_str());
    }
    // The console's locale, before setup_boot() installs and may synthesise a flash. The disc's
    // region is the only evidence here of which console the title was sold for, and a title that
    // reads the factory partition should not be told it is running on a Japanese machine because
    // that happened to be the hardcoded default.
    const auto region = dream::hle::region_from_name(cfg.region);
    bios.set_locale(dream::hle::Language::English, region, dream::hle::broadcast_for(region));
    sys.install();
    bios.setup_boot(cfg.entry);
    const std::vector<std::uint8_t> ipbin(sys.memory.ram() + 0x8000, sys.memory.ram() + 0x10000);
    std::memcpy(sys.memory.ram() + (cfg.load_address & (dream::mem::DcMemory::kRamSize - 1)),
                bytes.data(), bytes.size());
    // PowerVR core: register block and TA FIFO (headless: lists are parsed and counted, nothing
    // drawn).
    dream::pvr::Core pvr(sys.sched, sys.holly, sys.spg, sys.memory);
    sys.memory.map_mmio(dream::pvr::Core::kRegBase, dream::pvr::Core::kRegEnd, &pvr);
    sys.memory.map_mmio(dream::pvr::Core::kFifoBase, dream::pvr::Core::kFifoEnd, &pvr);
    // The hook fires before the chunk is parsed, so `ta.chunks` is still zero when the stop
    // throws; the success check below has to read this flag rather than the counter.
    bool reached_ta = false;
    if (stop_on_ta)
        pvr.on_first_ta_data = [&] {
            reached_ta = true;
            throw StopRun{"first TA FIFO data"};
        };
    // --dump-ta: capture one render's parameter stream for the renderer's tests. By default the
    // first substantial one is taken, since the earliest renders are often near-empty.
    if (!dump_ta.empty() || dump_ta_at_frame) {
        std::uint64_t seen = 0;
        bool vram_written = false;
        // A one-shot capture has to stop capturing, not merely forget where to write. Clearing
        // dump_ta alone left every later render falling through to the numbered branch below with
        // an empty stem, which writes ".000", ".001" and so on into the working directory: 64
        // hidden files for asking for one.
        bool one_shot_done = false;
        pvr.on_render = [&, seen, vram_written,
                         one_shot_done](const std::vector<std::uint32_t>& stream) mutable {
            if (one_shot_done)
                return;
            ++seen;
            // The "substantial" filter skips the near-empty renders a boot starts with, but a
            // caller who names a render by number means that one: a simple screen can be small,
            // and silently declining to capture it looks like the render never happened.
            const bool substantial = stream.size() > 8 * 64;
            if (!substantial && !dump_ta_frame && !dump_ta_at_frame)
                return;
            if (dump_ta_at_frame && sys.spg.frames() < dump_ta_at_frame)
                return;
            // --dump-ta-frame N captures that render alone; without it the first sixteen
            // substantial renders are written as FILE.000, FILE.001 and so on, so a bring-up can
            // look for the one that holds the scene.
            char name[512];
            if (dump_ta_at_frame) {
                std::snprintf(name, sizeof name, "%s", dump_ta.c_str());
            } else if (dump_ta_frame) {
                if (seen != dump_ta_frame)
                    return;
                std::snprintf(name, sizeof name, "%s", dump_ta.c_str());
            } else {
                static unsigned written = 0;
                if (written >= 64)
                    return;
                std::snprintf(name, sizeof name, "%s.%03u", dump_ta.c_str(), written++);
            }
            if (FILE* f = std::fopen(name, "wb")) {
                std::fwrite(stream.data(), 4, stream.size(), f);
                std::fclose(f);
                // The frame number as well as the render index: a visual fault is noticed at a
                // moment in the run, and without it there is no way to say which capture is the
                // screen being looked at.
                std::printf(
                    "wrote %s: render %llu at frame %llu, %zu parameter words (%zu chunks)\n", name,
                    static_cast<unsigned long long>(seen),
                    static_cast<unsigned long long>(sys.spg.frames()), stream.size(),
                    stream.size() / 8);
            }
            // Video memory belongs to the same moment as the display list: a texture a capture
            // refers to may be overwritten seconds later, and a dump taken at the end of the run
            // then decodes as noise. Written beside the first capture.
            if (!dump_vram.empty() && !vram_written) {
                vram_written = true;
                const std::string vpath = std::string(name) + ".vram";
                if (FILE* f = std::fopen(vpath.c_str(), "wb")) {
                    std::fwrite(sys.memory.vram(), 1, dream::mem::DcMemory::kVramSize, f);
                    std::fclose(f);
                }
                if (FILE* f = std::fopen((vpath + ".regs").c_str(), "wb")) {
                    for (std::uint32_t off = 0; off < 0x2000; off += 4) {
                        const std::uint32_t word = pvr.reg(off);
                        std::fwrite(&word, 4, 1, f);
                    }
                    std::fclose(f);
                }
                std::printf("wrote %s: video memory as it was for that render\n", vpath.c_str());
            }
            if (dump_ta_frame || dump_ta_at_frame)
                one_shot_done = true;
        };
    }
    // SH-4 DMAC and the Holly system block: channel-2 DMA is how Kamui submits display lists and
    // textures. The other system-bus DMA blocks (G1 at 0x005F7400, G2 at 0x005F7800, PVR DMA at
    // 0x005F7C00) are stored registers until WP2.5 (AICA DMA) needs them.
    dream::sh4::Dmac dmac(sys.memory);
    dream::holly::SysBlock sysblock(dmac, sys.holly, sys.memory, pvr);
    sys.memory.map_p4(dream::sh4::Dmac::kBase, dream::sh4::Dmac::kEnd, &dmac);
    sys.memory.map_mmio(dream::holly::SysBlock::kBase, dream::holly::SysBlock::kEnd, &sysblock);
    dream::holly::G2Dma g2(sys.sched, sys.holly, sys.memory);
    dream::mem::RegisterFile g1(0x005F7400u, 0x100 / 4), pvrdma(0x005F7C00u, 0x100 / 4),
        dma_triggers(0x005F6940u, 0x20 / 4);
    sys.memory.map_mmio(0x005F6940u, 0x005F6960u, &dma_triggers);  // SB_PDTNRM .. SB_G2DTEXT
    if (!std::getenv("DREAM_NO_G1_STUB"))  // unset the stub to see the G1 registers a title touches
        sys.memory.map_mmio(0x005F7400u, 0x005F7500u, &g1);
    sys.memory.map_mmio(dream::holly::G2Dma::kBase, dream::holly::G2Dma::kEnd, &g2);
    sys.memory.map_mmio(0x005F7C00u, 0x005F7D00u, &pvrdma);
    // On-chip modules the startup code programs but the runtime does not model yet: stored so the
    // writes neither fault nor abort (BSC, UBC, CPG/WDT, on-chip RTC), plus the serial port and
    // the cache address/data arrays, which cache-maintenance loops write.
    dream::mem::RegisterFile bsc(0xFF800000u, 0x50 / 4), ubc(0xFF200000u, 0x24 / 4),
        cpg(0xFFC00000u, 0x10 / 4), rtc(0xFFC80000u, 0x40 / 4);
    dream::mem::NullRegion cache_arrays;
    SerialCapture scif;
    sys.memory.map_p4(0xF0000000u, 0xF8000000u, &cache_arrays);
    sys.memory.map_p4(0xFF800000u, 0xFF800050u, &bsc);
    sys.memory.map_p4(0xFF200000u, 0xFF200024u, &ubc);
    sys.memory.map_p4(0xFFC00000u, 0xFFC00010u, &cpg);
    sys.memory.map_p4(0xFFC80000u, 0xFFC80040u, &rtc);
    sys.memory.map_p4(0xFFE80000u, 0xFFE80028u, &scif);
    // Maple bus with a standard controller in port A (no buttons pressed); VBlank-triggered
    // transfers come from the SPG.
    dream::maple::Bus maple(sys.sched, sys.holly, sys.memory);
    auto pad = std::make_unique<dream::maple::Controller>();
    dream::maple::Controller* pad_ptr = pad.get();
    // A memory card in the controller's first expansion slot, where the hardware puts one.
    dream::maple::MemoryCard* card_ptr = nullptr;
#ifdef RAY2DREAM_CRANELIFT
    if(diagnose_boot||synthetic_ta){
        auto card=std::make_unique<dream::maple::MemoryCard>();
        card->format_volatile();
        if(synthetic_ta){
            using namespace dream::maple;
            const uint32_t write[]{kStorage,0,0x44332211};
            Payload reply,readback;
            if(!card->formatted()||card->handle(kBlockWrite,write,3,reply)!=kDeviceReply||
               card->handle(kBlockRead,write,2,readback)!=kDataTransfer||
               readback.bytes().size()!=8+MemoryCard::kBlockSize||
               readback.bytes()[8]!=0x11||readback.bytes()[11]!=0x44||card->save()){
                std::fprintf(stderr,"Volatile VMU self-test failed\n");return 1;
            }
            std::puts("VOLATILE_VMU=PASS");
        }
        card_ptr=card.get();
        maple.attach_expansion(0,0,std::move(card));
        std::puts("memory card: volatile formatted VMU (no disk persistence)");
    } else
#endif
    if (!vmu.empty()) {
        auto card = std::make_unique<dream::maple::MemoryCard>();
        switch (card->load(vmu)) {
            case dream::maple::CardStatus::Ok:
                std::printf("memory card %s: %s\n", vmu.c_str(),
                            card->formatted() ? "formatted" : "present but not formatted");
                break;
            case dream::maple::CardStatus::Missing:
                // Made only when nothing is there. Titles do not all offer to format a blank card
                // -- Crazy Taxi reads the system block, finds no marker and simply refuses to save
                // -- so an empty file would be no better than none.
                if (no_create_vmu) {
                    std::fprintf(stderr,
                                 "no memory card at %s (drop --no-create-vmu to make one)\n",
                                 vmu.c_str());
                    return 2;
                }
                card->format();
                if (!card->save_as(vmu)) {
                    std::fprintf(stderr, "cannot create a memory card at %s\n", vmu.c_str());
                    return 2;
                }
                std::printf("memory card %s: created, formatted and empty\n", vmu.c_str());
                break;
            case dream::maple::CardStatus::WrongSize:
                // Never overwritten. save() rewrites the whole 128 KB after every block write, so
                // adopting a file that is not a card destroys it the moment the title saves.
                std::fprintf(stderr,
                             "%s is not a memory card image: a card is exactly %zu bytes.\n"
                             "Refusing to touch it. Point --vmu at a card, or at a path that does "
                             "not exist yet and one will be made.\n",
                             vmu.c_str(), dream::maple::MemoryCard::kImageSize);
                return 2;
            case dream::maple::CardStatus::Unreadable:
                std::fprintf(stderr, "cannot read the memory card image %s\n", vmu.c_str());
                return 2;
        }
        card_ptr = card.get();
        maple.attach_expansion(0, 0, std::move(card));
    }
    maple.attach(0, std::move(pad));
    sys.memory.map_mmio(dream::maple::Bus::kBase, dream::maple::Bus::kEnd, &maple);
    // Scripted controller presses (--press start@120,a@300): each is held for 8 frames.
    std::vector<std::pair<std::uint64_t, std::uint16_t>> scripted;
    {
        static const struct {
            const char* name;
            std::uint16_t bit;
        } kNames[] = {{"c", dream::maple::kC},       {"b", dream::maple::kB},
                      {"a", dream::maple::kA},       {"start", dream::maple::kStart},
                      {"up", dream::maple::kUp},     {"down", dream::maple::kDown},
                      {"left", dream::maple::kLeft}, {"right", dream::maple::kRight},
                      {"z", dream::maple::kZ},       {"y", dream::maple::kY},
                      {"x", dream::maple::kX}};
        std::string rest = presses;
        while (!rest.empty()) {
            const std::size_t comma = rest.find(',');
            std::string one = rest.substr(0, comma);
            rest = comma == std::string::npos ? std::string() : rest.substr(comma + 1);
            const std::size_t at = one.find('@');
            if (at == std::string::npos)
                continue;
            const std::string name = one.substr(0, at);
            const std::uint64_t frame = std::strtoull(one.c_str() + at + 1, nullptr, 0);
            for (const auto& n : kNames)
                if (name == n.name)
                    scripted.push_back({frame, n.bit});
        }
    }
    sys.spg.on_vblank_out = [&] {
        if (!scripted.empty()) {
            const std::uint64_t f = sys.spg.frames();
            std::uint16_t held = 0;
            for (const auto& [start, bit] : scripted)
                if (f >= start && f < start + 8)
                    held |= bit;
            pad_ptr->state.buttons = static_cast<std::uint16_t>(0xFFFFu & ~held);
        }
        maple.vblank();
    };
#ifdef DREAM_WITH_RENDERER
    // --window: the renderer, the offscreen target and the window, hung off the same two hooks the
    // headless run uses. Both hooks may already be taken (--dump-ta captures renders, the scripted
    // presses run at vblank), so each is chained rather than replaced.
    double render_wall_s=0, present_wall_s=0, pace_wall_s=0;
    std::uint64_t pacing_rebases=0;
    double pacing_rebased_s=0;
    std::unique_ptr<Live> live;
    ray2dream::RealtimePacer pacer(std::chrono::steady_clock::now());
    if (window_mode) {
        live = std::make_unique<Live>(sys.memory, pvr);
        live->writeback = writeback;
        bool desktop_fullscreen=std::getenv("RAY2DREAM_DESKTOP_FULLSCREEN")!=nullptr;
#ifdef RAY2DREAM_DIRECT_BOOT
        if (direct && argc==1) {
            // Plain double-click is now the validated fast path, with no external launcher.
            desktop_fullscreen=true;
            live->coalesce_present=true;
            live->gpu_present=true;
        }
#endif
        live->window.set_desktop_fullscreen(desktop_fullscreen);
        live->show_fps = start_with_fps;
        live->widescreen_output = widescreen_output;
        live->full_hd = full_hd;
        live->adaptive_resolution = adaptive_resolution;
#ifdef RAY2DREAM_DIRECT_BOOT
        // Only the USA disc has been observed in real aspect captures; other editions keep manual mode.
        live->auto_guest_aspect = direct && aspect_auto && cfg.product == "17707N";
#endif
        live->shot_presented = shot_presented;
        live->window.set_present_mode(present_mode);
        live->screenshot_at = screenshot_at;
        live->capture_at = capture_at;
        // The window names the title being run. The config is the only place that name is written
        // down for a human, and a config without one still gets a window with a name on it.
        if (!live->start(
                scale, validation,
#ifdef RAY2DREAM_DIRECT_BOOT
                direct ? std::string("Ray2Dream") :
#endif
                cfg.title.empty() ? std::string("Dream Recomp") : cfg.title + " - Dream Recomp")) {
            std::fprintf(stderr, "window: %s\n", live->error.c_str());
            return 2;
        }
        // After the window, because resolving a binding's name to a code needs SDL initialised.
        live->bindings_path =
            bindings_file_set ? bindings_file : dream::render::vk::default_bindings_path();
        live->load_bindings();
        if (adaptive_resolution) std::printf("Ray2Dream adaptive resolution: enabled, FHD ceiling, storage limit=%llu bytes\n",static_cast<unsigned long long>(live->storage_limit));
        std::printf("Ray2Dream display startup: %s\n", live->window.desktop_fullscreen()?"desktop fullscreen":"windowed");
        std::printf("Ray2Dream display aspect: %s\n",live->auto_guest_aspect ? "auto (follows original Video menu; F2 disabled)" : widescreen_output ? "manual 16:9 (F2 toggles)" : "manual 4:3 (F2 toggles)");
        std::printf("F9 toggles desktop fullscreen; F1 (or a pad's select button) opens the controller bindings\n");
        auto previous_render = std::move(pvr.on_render);
        pvr.on_render = [&live, &sys, &pvr, &fast_forward, &render_wall_s, previous_render](const std::vector<std::uint32_t>& stream) {
            if (previous_render)
                previous_render(stream);
            if(fast_forward && !live->writeback && pvr.renders%4!=0) return;
            const auto render_start=std::chrono::steady_clock::now();
            live->render(stream,sys.spg.frames());
            render_wall_s+=std::chrono::duration<double>(std::chrono::steady_clock::now()-render_start).count();
        };
        // Real time, so the title runs at the speed it was written for. The guest clock is the
        // reference: sleep only while ahead of it, never speed anything up to catch up, because a
        // frame that took too long is gone and pretending otherwise makes the audio stutter.
        // Wall-clock time the guest was stopped for, which the pacing below owes back. Without it
        // the run would sprint to catch up the moment the binding screen closed.
        auto previous_vblank = std::move(sys.spg.on_vblank_out);
        sys.spg.on_vblank_out = [&, previous_vblank]() mutable {
            if (previous_vblank)
                previous_vblank();
            const auto present_start=std::chrono::steady_clock::now();
            const bool keep_open=live->present(sys.spg.frames(), sys.ctx.cycles, fast_forward && sys.spg.frames()%4!=0);
            present_wall_s+=std::chrono::duration<double>(std::chrono::steady_clock::now()-present_start).count();
            if (!keep_open) throw StopRun{"the window was closed"};
            // The binding screen stops the guest rather than drawing over a running one: nobody
            // rebinds a control mid-corner, and a control being captured cannot also be played.
            // The window keeps presenting, so the screen still draws and still answers the player.
            if (live->menu.is_open()) {
                const auto paused_at = std::chrono::steady_clock::now();
                while (live->menu.is_open()) {
                    if (!live->present(sys.spg.frames(), sys.ctx.cycles))
                        throw StopRun{"the window was closed"};
                    // Enough to keep the screen responsive without spinning a core on a still
                    // picture; the guest clock is not advancing, so there is nothing to keep up
                    // with.
                    std::this_thread::sleep_for(std::chrono::milliseconds(8));
                }
                pacer.pause(std::chrono::steady_clock::now() - paused_at);
            }
            using Control=dream::render::vk::Control;
            if(!live->menu.is_open()) {
#ifdef RAY2DREAM_CRANELIFT
                if(live->window.pressed(Control::NextSlot)||live->window.pressed(Control::PrevSlot)||
                   live->window.pressed(Control::SaveState)||live->window.pressed(Control::LoadState))
                    live->notify("SAVE STATES DISABLED IN CRANELIFT EXPERIMENT");
#else
                if(live->window.pressed(Control::NextSlot)) { state_slot=(state_slot+1)%10; live->notify("STATE SLOT "+std::to_string(state_slot)); }
                if(live->window.pressed(Control::PrevSlot)) { state_slot=(state_slot+9)%10; live->notify("STATE SLOT "+std::to_string(state_slot)); }
                if(live->window.pressed(Control::SaveState)) state_request=1;
                else if(live->window.pressed(Control::LoadState)) state_request=2;
#endif
                bool faster=live->window.held(Control::FastForward);
                if(faster!=fast_forward) {
                    fast_forward=faster; if(reset_audio) reset_audio();
                    pacer.reset(std::chrono::steady_clock::now(),sys.ctx.cycles);
                    live->notify(faster?"FAST FORWARD":"NORMAL SPEED");
                }
            }
            // Scripted presses win while they are held, so --press still works with a window open.
            if (scripted.empty() || pad_ptr->state.buttons == 0xFFFFu)
                live->read_controls(pad_ptr->state);
            if (unthrottled || fast_forward)
                return;
            const auto now = std::chrono::steady_clock::now();
            const auto delay = pacer.delay(now, sys.ctx.cycles);
            pacing_rebases = pacer.rebases();
            pacing_rebased_s = std::chrono::duration<double>(pacer.rebased()).count();
            if (delay > ray2dream::RealtimePacer::Duration::zero()) {
                std::this_thread::sleep_for(delay);
                pace_wall_s+=std::chrono::duration<double>(std::chrono::steady_clock::now()-now).count();
            }
        };
    }
#endif
    // Real-time clock: the host date at start, then one tick per guest second.
    // AICA control block with the ARM7 that runs the title's sound driver from sound RAM
    // (WP2.5; no sound generation yet).
    dream::aica::Aica aica(sys.sched, sys.holly, sys.memory);
    sys.memory.map_mmio(dream::aica::Aica::kRegBase, dream::aica::Aica::kRegEnd, &aica);
    // ARM7 program-counter histogram sampled once per 44.1 kHz tick (where the driver spends its
    // time), and the optional recording.
    std::unordered_map<std::uint32_t, std::uint64_t> arm_pcs;
    std::vector<std::int16_t> pcm;  // interleaved L/R
#ifdef DREAM_WITH_AUDIO
    // Playback follows the window by default: a run with a picture should have sound, and a
    // headless run is usually being measured, where a device consuming at its own rate would pace
    // the guest rather than the other way round.
    dream::audio::Sink sink;
    reset_audio=[&]{sink.discard();};
    const bool want_audio = !no_audio && (audio || window_mode);
    if (want_audio) {
        if (sink.open())
            std::printf("audio: playing through the default device\n");
        else
            std::fprintf(stderr, "audio: %s\n", sink.error().c_str());
    }
#else
    // Asking for sound from a build that cannot make any should say so, but it is not worth
    // refusing the run over: --window implies audio, and a build without SDL3 should still show a
    // picture. --wav still records what the mixer produced.
    if (audio && !no_audio)
        std::fprintf(stderr,
                     "audio: this build has no playback (SDL3 was not found); --wav still records "
                     "the mixer's output\n");
    (void)no_audio;
#endif
    aica.on_sample = [&](std::int16_t l, std::int16_t r) {
        ++arm_pcs[aica.arm.next_pc()];
#ifdef DREAM_WITH_AUDIO
        if(!fast_forward) sink.push(l, r);
#endif
        if (!wav.empty() && pcm.size() < 44100u * 2u * 600u) {  // cap at ten minutes
            pcm.push_back(l);
            pcm.push_back(r);
        }
    };
    // The console's clock. Seeded from the host clock so a title shows the right date, but that
    // makes two runs of the same build diverge, and a run that cannot be repeated cannot be
    // compared against another. --rtc-seed fixes it.
    dream::aica::Rtc aica_rtc((rtc_seed ? static_cast<std::uint32_t>(rtc_seed)
                                        : static_cast<std::uint32_t>(std::time(nullptr))) +
                              dream::aica::Rtc::kUnixEpochOffset);
    sys.memory.map_mmio(dream::aica::Rtc::kBase, dream::aica::Rtc::kEnd, &aica_rtc);
    int rtc_tick = -1;
    rtc_tick = sys.sched.add("rtc", [&](std::uint64_t, std::uint64_t) {
        aica_rtc.tick();
        sys.sched.request(rtc_tick, 200'000'000ull);
    });
    sys.sched.request(rtc_tick, 200'000'000ull);
    // Frame and time limits, checked once per scanline.
    int tick = -1;
    std::uint64_t limit_cycles_origin=0,limit_frames_origin=0;
    const std::uint64_t period = sys.spg.line_cycles();
    // The first access to an address that is not in the memory map is the moment a run started
    // going wrong: everything after it is the guest following garbage. The fault log counts them
    // but records neither when nor from where, so the watchdog catches the transition and reports
    // the frame and the call site. DREAM_STOP_ON_UNMAPPED=1 stops there instead of carrying on,
    // which is what makes the cause reachable rather than the 220-millionth symptom.
    const bool stop_on_unmapped = std::getenv("DREAM_STOP_ON_UNMAPPED") != nullptr;
    bool unmapped_reported = false;
    // Western V1.003/V1.002: the failing guest routine indexes a 16-pointer table
    // at root+28. Preserve bounded history without continuous stderr I/O.
    const bool engine_probe = std::getenv("RAY2DREAM_TRACE_ENGINE") &&
        (cfg.product=="17707N" || cfg.product=="17707D");
    const bool pointer_probe = !engine_probe && std::getenv("RAY2DREAM_TRACE_POINTER_TABLE") &&
        (cfg.product=="17707N" || cfg.product=="17707D");
    constexpr std::uint32_t pointer_root_addr=0x8c0bde44u;
    struct PointerEvent {
        std::uint64_t frame, cycles;
        std::uint32_t pc, pr, writer, root, old_value, new_value;
        int slot;
        unsigned size;
    };
    std::array<PointerEvent,256> pointer_history{};
    std::uint64_t pointer_events=0;
    std::uint32_t pointer_root=0;
    std::array<std::uint32_t,16> pointer_slots{};
    bool pointer_root_seen=false, pointer_slots_seen=false;
    auto raw_word=[&](std::uint32_t a) {
        std::uint32_t v=0;
        std::memcpy(&v,sys.memory.ram()+(a & (dream::mem::DcMemory::kRamSize-1)),4);
        return v;
    };
    // Engine.c dispatcher and ERM record in the verified western executable.
    // Two existing alias-aware watch ranges, no changes to guest data or dispatch.
    constexpr std::uint32_t engine_mode_addr=0x8c123b08u, erm_addr=0x8c11f6acu;
    struct EngineEvent {
        std::uint64_t frame,cycles;
        std::uint32_t pc,pr,writer,mode,error,detail;
    };
    std::array<EngineEvent,128> engine_history{};
    std::uint64_t engine_events=0;
    std::uint32_t last_mode=~0u,last_error=~0u,last_detail=~0u;
    unsigned engine_backtraces=0;
    auto engine_sample=[&](std::uint32_t writer,unsigned) {
        if (!engine_probe) return;
        const auto mode=raw_word(engine_mode_addr)&255u;
        const auto error=raw_word(erm_addr),detail=raw_word(erm_addr+4);
        if(mode==last_mode && error==last_error && detail==last_detail)return;
        const bool changed_mode=mode!=last_mode;
        const bool new_error=(error&0xffffu)!=0 && (error&0xffffu)!=(last_error&0xffffu);
        engine_history[engine_events++%engine_history.size()]={sys.spg.frames(),sys.ctx.cycles,
            sys.ctx.pc,sys.ctx.pr,writer,mode,error,detail};
        if ((changed_mode || new_error) && writer && engine_backtraces<32) {
            ++engine_backtraces;
            std::fprintf(stderr,"Ray2Dream engine event: frame=%llu cycles=%llu PC=%08x PR=%08x writer=%08x mode=%u ERM=%08x detail=%08x\n",
                static_cast<unsigned long long>(sys.spg.frames()),static_cast<unsigned long long>(sys.ctx.cycles),
                sys.ctx.pc,sys.ctx.pr,writer,mode,error,detail);
            for(unsigned i=0;i<16;i+=4)std::fprintf(stderr,"  r%-2u %08x r%-2u %08x r%-2u %08x r%-2u %08x\n",i,sys.ctx.r[i],i+1,sys.ctx.r[i+1],i+2,sys.ctx.r[i+2],i+3,sys.ctx.r[i+3]);
            print_guest_backtrace();
        }
        last_mode=mode;last_error=error;last_detail=detail;
    };
    auto engine_dump=[&]() {
        if(!engine_probe)return;
        engine_sample(0,0);
        std::fprintf(stderr,"Ray2Dream engine history: %llu events mode=%u ERM=%08x detail=%08x\n",static_cast<unsigned long long>(engine_events),last_mode,last_error,last_detail);
        const auto begin=engine_events>engine_history.size()?engine_events-engine_history.size():0;
        for(auto i=begin;i<engine_events;++i){const auto& e=engine_history[i%engine_history.size()];
            std::fprintf(stderr,"  engine history frame=%llu cycles=%llu PC=%08x PR=%08x writer=%08x mode=%u ERM=%08x detail=%08x\n",static_cast<unsigned long long>(e.frame),static_cast<unsigned long long>(e.cycles),e.pc,e.pr,e.writer,e.mode,e.error,e.detail);}
        for(unsigned i=0;i<16;i+=4)std::fprintf(stderr,"  ERM record +%u = %08x\n",i,raw_word(erm_addr+i));
        // Bounded raw formatted message, not interpreted as a format string.
        char msg[257]{};
        const auto* src=sys.memory.ram()+((erm_addr+16)&(dream::mem::DcMemory::kRamSize-1));
        for(unsigned i=0;i<256 && src[i];++i)msg[i]=src[i]>=32 && src[i]<=126 ? static_cast<char>(src[i]):'.';
        std::fprintf(stderr,"  ERM formatted message (raw): %s\n",msg);
    };
    if(engine_probe){
        sys.memory.ram_probe_root=engine_mode_addr&(dream::mem::DcMemory::kRamSize-1);
        sys.memory.ram_probe_root_size=1;
        sys.memory.ram_probe_table=erm_addr&(dream::mem::DcMemory::kRamSize-1);
        sys.memory.ram_probe_table_size=16;
        sys.memory.on_ram_probe=engine_sample;
        engine_sample(0,0);
        std::printf("Ray2Dream engine mode/ERM probe enabled (bounded history)\n");
    }
    auto pointer_sample=[&](std::uint32_t writer,unsigned size) {
        if (!pointer_probe) return;
        auto record=[&](int slot,std::uint32_t old_value,std::uint32_t new_value) {
            pointer_history[pointer_events++ % pointer_history.size()]={sys.spg.frames(),sys.ctx.cycles,
                sys.ctx.pc,sys.ctx.pr,writer,pointer_root,old_value,new_value,slot,size};
        };
        const auto root=raw_word(pointer_root_addr);
        if (!pointer_root_seen || root!=pointer_root) {
            const auto old=pointer_root;
            pointer_root=root; pointer_root_seen=true; pointer_slots_seen=false;
            record(-1,old,root);
        }
        const auto off=root & (dream::mem::DcMemory::kRamSize-1);
        const bool valid=(root & 0x1c000000u)==0x0c000000u && !(root&3u) &&
            off<=dream::mem::DcMemory::kRamSize-100u;
        sys.memory.ram_probe_table=valid?off+28u:dream::mem::DcMemory::kRamSize;
        sys.memory.ram_probe_table_size=valid?64u:0u;
        if (!valid) { pointer_slots_seen=false; return; }
        for (unsigned i=0;i<16;++i) {
            const auto value=raw_word(root+28u+4u*i);
            if (!pointer_slots_seen || value!=pointer_slots[i]) record(static_cast<int>(i),pointer_slots[i],value);
            pointer_slots[i]=value;
        }
        pointer_slots_seen=true;
    };
    auto pointer_dump=[&]() {
        if (!pointer_probe) return;
        pointer_sample(0,0);
        std::fprintf(stderr,"Ray2Dream pointer table: root=%08x valid=%u events=%llu (slot -1=root, writer=0 means sampled)\n",
            pointer_root,unsigned(pointer_slots_seen),static_cast<unsigned long long>(pointer_events));
        if (pointer_slots_seen) for(unsigned i=0;i<16;++i)
            std::fprintf(stderr,"  slot %u at %08x = %08x\n",i,pointer_root+28u+i*4u,pointer_slots[i]);
        const auto begin=pointer_events>pointer_history.size()?pointer_events-pointer_history.size():0;
        for (auto i=begin;i<pointer_events;++i) {
            const auto& e=pointer_history[i%pointer_history.size()];
            std::fprintf(stderr,"  table event frame=%llu cycles=%llu PC=%08x PR=%08x writer=%08x size=%u root=%08x slot=%d %08x -> %08x\n",
                static_cast<unsigned long long>(e.frame),static_cast<unsigned long long>(e.cycles),e.pc,e.pr,e.writer,e.size,e.root,e.slot,e.old_value,e.new_value);
        }
    };
    if (pointer_probe) {
        sys.memory.ram_probe_root=pointer_root_addr & (dream::mem::DcMemory::kRamSize-1);
        sys.memory.ram_probe_root_size=4;
        sys.memory.on_ram_probe=pointer_sample;
        pointer_sample(0,0);
        std::printf("Ray2Dream pointer table probe enabled (bounded history)\n");
    }

    const bool trace_first_fault = std::getenv("RAY2DREAM_TRACE_FIRST_FAULT") != nullptr;
    if (stop_on_unmapped || trace_first_fault) {
        sys.memory.on_unmapped = [&](std::uint32_t addr, unsigned size, bool write) {
            if (unmapped_reported)
                return;
            unmapped_reported = true;
            std::fprintf(stderr,
                         "unmapped %s%u of 0x%08x at frame %llu: pc 0x%08x pr 0x%08x r15 0x%08x\n",
                         write ? "write" : "read", size * 8, addr,
                         static_cast<unsigned long long>(sys.spg.frames()), sys.ctx.pc, sys.ctx.pr,
                         sys.ctx.r[15]);
            for (unsigned i = 0; i < 16; i += 4)
                std::fprintf(stderr, "  r%-2u %08x  r%-2u %08x  r%-2u %08x  r%-2u %08x\n", i,
                             sys.ctx.r[i], i + 1, sys.ctx.r[i + 1], i + 2, sys.ctx.r[i + 2], i + 3,
                             sys.ctx.r[i + 3]);
            std::fprintf(stderr, "  SR=%08x FPSCR=%08x SPC=%08x SSR=%08x VBR=%08x cycles=%llu\n",
                         dream::sh4::read_sr(sys.ctx), sys.ctx.fpscr, sys.ctx.spc, sys.ctx.ssr,
                         sys.ctx.vbr, static_cast<unsigned long long>(sys.ctx.cycles));
            print_guest_backtrace();
            pointer_dump();
            engine_dump();
            const auto sp = sys.ctx.r[15];
            // Inspect raw main RAM only, without invoking memory/device callbacks.
            if ((sp & 0x1c000000u) == 0x0c000000u) {
                for (unsigned i=0; i<128; i+=4) {
                    const auto address=sp+i;
                    const auto offset=address & (dream::mem::DcMemory::kRamSize-1);
                    if (offset > dream::mem::DcMemory::kRamSize-4) break;
                    std::uint32_t word;
                    std::memcpy(&word, sys.memory.ram()+offset, sizeof(word));
                    std::fprintf(stderr,"  fault stack %08x: %08x\n",address,word);
                }
            }
            if (stop_on_unmapped) throw StopRun{"first unmapped memory access"};
        };
    }
    // --write-hash: one line per frame, so two runs can be lined up against each other. The first
    // line that differs is the frame a divergence began, which is usually long before the run
    // visibly fails.
    FILE* hash_file = nullptr;
    std::uint64_t hashed_frame = ~0ull;
    if (!write_hash.empty()) {
        hash_file = std::fopen(write_hash.c_str(), "w");
        if (!hash_file) {
            std::fprintf(stderr, "cannot write %s\n", write_hash.c_str());
            return 2;
        }
        sys.memory.hash_writes = true;
        sys.memory.hash_mask_segment = mask_segment;
        std::fprintf(hash_file, "# frame cycles hash writes\n");
    }
    FILE* log_file = nullptr;
    if (!write_log.empty()) {
        log_file = std::fopen(write_log.c_str(), "w");
        if (!log_file) {
            std::fprintf(stderr, "cannot write %s\n", write_log.c_str());
            return 2;
        }
        sys.memory.hash_writes = true;
        sys.memory.hash_mask_segment = mask_segment;
        sys.memory.log_from = log_from;
        sys.memory.log_to = log_from + (log_count ? log_count : 1000000ull);
        sys.memory.on_hashed_write = [&](std::uint64_t index, std::uint32_t addr,
                                         std::uint64_t value, unsigned size) {
            std::fprintf(log_file, "%llu %08x %u %016llx pc %08x pr %08x\n",
                         static_cast<unsigned long long>(index), addr, size,
                         static_cast<unsigned long long>(value), sys.ctx.pc, sys.ctx.pr);
        };
    }
    // Diagnostic only: a guest can get stuck with valid memory accesses and no new PVR renders.
    // Record bounded evidence at a mask change and once per render-stall episode. No IRQ or timing changes.
    const bool trace_sdk_stall = std::getenv("RAY2DREAM_TRACE_SDK_STALL") != nullptr;
    auto sdk_snapshot = [&](const char* reason) {
        std::fprintf(stderr, "Ray2Dream SDK probe: %s frame=%llu cycles=%llu renders=%llu done=%llu swaps=%llu pc=%08x pr=%08x SR=%08x nesting=%u\n",
                     reason, static_cast<unsigned long long>(sys.spg.frames()),
                     static_cast<unsigned long long>(sys.ctx.cycles), static_cast<unsigned long long>(pvr.renders),
                     static_cast<unsigned long long>(pvr.renders_done), static_cast<unsigned long long>(pvr.frame_swaps),
                     sys.ctx.pc, sys.ctx.pr, dream::sh4::read_sr(sys.ctx), sys.nesting);
        std::fprintf(stderr,"  Holly IST=%08x/%08x/%08x IML2=%08x/%08x/%08x IML4=%08x/%08x/%08x IML6=%08x/%08x/%08x\n",
                     sys.holly.istnrm,sys.holly.istext,sys.holly.isterr,sys.holly.iml2nrm,sys.holly.iml2ext,sys.holly.iml2err,
                     sys.holly.iml4nrm,sys.holly.iml4ext,sys.holly.iml4err,sys.holly.iml6nrm,sys.holly.iml6ext,sys.holly.iml6err);
        std::fprintf(stderr,"  SPC=%08x SSR=%08x VBR=%08x GBR=%08x FPSCR=%08x\n",sys.ctx.spc,sys.ctx.ssr,sys.ctx.vbr,sys.ctx.gbr,sys.ctx.fpscr);
        for (unsigned i=0;i<16;i+=4)
            std::fprintf(stderr,"  r%-2u %08x r%-2u %08x r%-2u %08x r%-2u %08x\n",i,sys.ctx.r[i],i+1,sys.ctx.r[i+1],i+2,sys.ctx.r[i+2],i+3,sys.ctx.r[i+3]);
        const auto sp=sys.ctx.r[15];
        if ((sp & 0x1c000000u)==0x0c000000u) {
            const auto offset=sp & (dream::mem::DcMemory::kRamSize-1);
            for (unsigned i=0;i<256 && offset+i<=dream::mem::DcMemory::kRamSize-4;i+=4) {
                std::uint32_t word;
                std::memcpy(&word,sys.memory.ram()+offset+i,sizeof(word));
                std::fprintf(stderr,"  SDK stack %08x: %08x\n",sp+i,word);
            }
        }
        // These are raw RAM observations, not device reads. Western SDK state from earlier traces.
        if (cfg.product=="17707N" || cfg.product=="17707D") {
            for (std::uint32_t a=0x0c2ed860u;a<0x0c2ed8a0u;a+=4) {
                std::uint32_t word;
                std::memcpy(&word,sys.memory.ram()+(a & (dream::mem::DcMemory::kRamSize-1)),sizeof(word));
                std::fprintf(stderr,"  SDK state %08x: %08x\n",a,word);
            }
        }
        print_guest_backtrace();
        pointer_dump();
        engine_dump();
        std::fflush(stderr);
    };
    std::uint64_t sdk_seen_frame=~0ull, sdk_last_render_frame=0, sdk_last_render_count=0;
    bool sdk_stall_reported=false;
    std::uint64_t pointer_seen_frame=~0ull;
    tick = sys.sched.add("watchdog", [&](std::uint64_t now, std::uint64_t) {
        if ((pointer_probe || engine_probe) && pointer_seen_frame!=sys.spg.frames()) {
            pointer_seen_frame=sys.spg.frames();
            pointer_sample(0,0); // also catch updates from paths that bypass stores
            engine_sample(0,0);
        }
        if (trace_sdk_stall && sys.spg.frames()!=sdk_seen_frame) {
            sdk_seen_frame=sys.spg.frames();
            if (pvr.renders!=sdk_last_render_count) {
                sdk_last_render_count=pvr.renders;
                sdk_last_render_frame=sdk_seen_frame;
                sdk_stall_reported=false;
            } else if (!sdk_stall_reported && pvr.renders>100 && sdk_seen_frame-sdk_last_render_frame>=120 && sys.holly.iml6nrm==0) {
                sdk_stall_reported=true;
                sdk_snapshot("no new render for >=120 frames with level 6 mask zero");
            }
        }
        if (hash_file && sys.spg.frames() != hashed_frame) {
            hashed_frame = sys.spg.frames();
            std::fprintf(hash_file, "%llu %llu %016llx %llu\n",
                         static_cast<unsigned long long>(hashed_frame),
                         static_cast<unsigned long long>(now),
                         static_cast<unsigned long long>(sys.memory.write_hash),
                         static_cast<unsigned long long>(sys.memory.writes_hashed));
        }
        if (!unmapped_reported && sys.memory.faults().total() != 0) {
            unmapped_reported = true;
            std::fprintf(stderr,
                         "first unmapped access by frame %llu (%.3f guest s): pc 0x%08x pr 0x%08x "
                         "r15 0x%08x\n",
                         static_cast<unsigned long long>(sys.spg.frames()),
                         static_cast<double>(now) / 200e6, sys.ctx.pc, sys.ctx.pr, sys.ctx.r[15]);
            for (unsigned i = 0; i < 16; i += 4)
                std::fprintf(stderr, "  r%-2u %08x  r%-2u %08x  r%-2u %08x  r%-2u %08x\n", i,
                             sys.ctx.r[i], i + 1, sys.ctx.r[i + 1], i + 2, sys.ctx.r[i + 2], i + 3,
                             sys.ctx.r[i + 3]);
            unsigned shown = 0;
            for (const auto& r : sys.memory.faults().records()) {
                if (shown++ >= 8)
                    break;
                std::fprintf(stderr, "  %s%u 0x%08x x%llu\n", r.write ? "write" : "read", r.size,
                             r.addr, static_cast<unsigned long long>(r.count));
            }
            if (stop_on_unmapped)
                throw StopRun{"first unmapped memory access"};
        }
        if (max_frames && sys.spg.frames() >= limit_frames_origin && sys.spg.frames()-limit_frames_origin >= max_frames)
            throw StopRun{"frame limit"};
        if (max_seconds && now >= limit_cycles_origin && now-limit_cycles_origin >= max_seconds * 200'000'000ull)
            throw StopRun{"time limit"};
        sys.sched.request(tick, period);
    });
    sys.sched.request(tick, period);
    // Optional register sampler: every N cycles record pc (last call site), r15, r0, sr.
    struct Sample {
        std::uint64_t cycles;
        std::uint32_t pc, r15, r10, sr, pr;
    };
    std::vector<Sample> samples;
    int sampler = -1;
    if (sample_every) {
        sampler = sys.sched.add("sampler", [&](std::uint64_t now, std::uint64_t) {
            samples.push_back({now, sys.ctx.pc, sys.ctx.r[15], sys.ctx.r[10],
                               dream::sh4::read_sr(sys.ctx), sys.ctx.pr});
            sys.sched.request(sampler, sample_every);
        });
        sys.sched.request(sampler, sample_every);
    }

#ifdef DREAM_DEV_INTERPRETER
    // DREAM_INTERP_RANGE=lo:hi hides the translations in that range so the interpreter runs them
    // (bisection aid for translated-code bugs; see docs/runtime-devinterp.md).
    if (const char* range = std::getenv("DREAM_INTERP_RANGE")) {
        const char* colon = std::strchr(range, ':');
        if (colon)
            dream::sh4::set_interpret_range(
                static_cast<std::uint32_t>(std::strtoul(range, nullptr, 0)),
                static_cast<std::uint32_t>(std::strtoul(colon + 1, nullptr, 0)));
    }
    // DREAM_INTERP_FUNCS=addr,addr,... hides those individual functions, so a set can be shrunk
    // until putting any member back brings a fault return. A range finds the neighbourhood; this
    // finds the function.
    // DREAM_INTERP_FUNCS=lo:hi,lo:hi,... hides those whole functions, so a set can be shrunk until
    // putting any member back brings a fault return. A range finds the neighbourhood; this finds
    // the function.
    if (const char* list = std::getenv("DREAM_INTERP_FUNCS")) {
        std::vector<std::pair<std::uint32_t, std::uint32_t>> fns;
        for (const char* p = list; *p;) {
            char* end = nullptr;
            const unsigned long lo = std::strtoul(p, &end, 0);
            if (end == p)
                break;
            unsigned long hi = lo;
            if (*end == ':')
                hi = std::strtoul(end + 1, &end, 0);
            fns.push_back({static_cast<std::uint32_t>(lo), static_cast<std::uint32_t>(hi)});
            p = (*end == ',') ? end + 1 : end;
        }
        dream::sh4::set_interpret_functions(fns);
        std::printf("interpreting %zu named functions\n", fns.size());
    }
#endif
    // DREAM_WATCH_WRITE=addr[:len]: log every guest store into that range with the last call
    // site, PR and r15 (development aid).
    const char* wv = std::getenv("DREAM_WATCH_WRITE");
    if (wv || trace_sdk_stall) {
        if (wv) {
        const std::uint32_t lo =
            static_cast<std::uint32_t>(std::strtoul(wv, nullptr, 0)) & 0x1FFFFFFFu;
        const char* colon = std::strchr(wv, ':');
        const std::uint32_t len =
            colon ? static_cast<std::uint32_t>(std::strtoul(colon + 1, nullptr, 0)) : 4u;
        sys.memory.watch_lo = lo;
        sys.memory.watch_hi = lo + len;
        }
        sys.memory.on_watch_write = [&](std::uint32_t a, std::uint32_t v, unsigned size) {
            const auto phys=a&0x1fffffffu;
            if(phys>=0x005f6910u && phys<=0x005f6938u) {
                static std::array<std::uint32_t,11> last{};
                static std::array<bool,11> seen{};
                const auto idx=(phys-0x005f6910u)/4;
                if(seen[idx]&&last[idx]==v)return;
                if (phys==0x005f6930u && seen[idx] && last[idx]!=0 && v==0 && trace_first_fault) {
                    std::fprintf(stderr,"Ray2Dream IRQ level 6 mask disabled: previous=%08x frame=%llu SR=%08x\n",last[idx],static_cast<unsigned long long>(sys.spg.frames()),dream::sh4::read_sr(sys.ctx));
                    if (trace_sdk_stall) sdk_snapshot("level 6 normal mask cleared (before MMIO write)");
                    else print_guest_backtrace();
                }
                seen[idx]=true;last[idx]=v;
            }
            if(phys==0x005f8008u || (phys>=0x005f6910u&&phys<=0x005f6938u)) {
                std::fprintf(stderr,"mmio: %08x=%08x PC=%08x PR=%08x SR=%08x frame=%llu\n",a,v,sys.ctx.pc,sys.ctx.pr,dream::sh4::read_sr(sys.ctx),static_cast<unsigned long long>(sys.spg.frames()));
                return;
            }
            std::fprintf(
                stderr,
                "watch: write%u 0x%08x = 0x%08x at pc 0x%08x pr 0x%08x r15 0x%08x frame %llu\n",
                size * 8, a, v, sys.ctx.pc, sys.ctx.pr, sys.ctx.r[15],
                static_cast<unsigned long long>(sys.spg.frames()));
        };
    }
#ifdef DREAM_DEV_INTERPRETER
    dream::devinterp::Replay replay(sys.ctx, sys.memory);
    if (replay_all || replay_self_check || !replay_only.empty()) {
        for (const char* p = replay_only.c_str(); *p;) {
            char* end = nullptr;
            const unsigned long v = std::strtoul(p, &end, 0);
            if (end == p)
                break;
            replay.only.push_back(static_cast<std::uint32_t>(v));
            p = (*end == ',') ? end + 1 : end;
        }
        replay.interrupts = &sys.interrupts_delivered;
        replay.self_check = replay_self_check;
        dream::devinterp::set_replay(&replay);
        std::printf(
            "replay: comparing %s against %s\n",
            replay.only.empty() ? "every function" : "the named functions",
            replay_self_check ? "the translated code again (self-check)" : "the interpreter");
    }
#else
    (void)replay_all;
    (void)replay_self_check;
    (void)replay_only;
#endif
#ifdef RAY2DREAM_CRANELIFT
    if(interpret_all||replay_all||replay_self_check||!replay_only.empty()){
        std::fprintf(stderr,"Interpreter/replay options are unavailable in this native-only experiment\n");return 2;
    }
    sys.native_only=true;
#else
    dream::sh4::GuestFn entry = dream::sh4::find_function(cfg.entry);
    if (!entry) {
        std::fprintf(stderr, "no translated function at entry 0x%08x\n", cfg.entry);
        return 2;
    }
#endif
    dream::StateCodec state_codec{sys,bios,pvr,dmac,sysblock,g2,maple,*pad_ptr,card_ptr,aica,aica_rtc,
        {&g1,&pvrdma,&dma_triggers,&bsc,&ubc,&cpg,&rtc},dream::state_hash(bytes.data(),bytes.size())^dream::state_hash(cfg.product.data(),cfg.product.size())};
    const auto env_frame=[](const char* key) { const char* value=std::getenv(key);return value?std::strtoull(value,nullptr,10):0ull; };
    const auto auto_save=env_frame("RAY2DREAM_STATE_SAVE_AT"), auto_load=env_frame("RAY2DREAM_STATE_LOAD_AT");
    bool did_save=false,did_load=false;
    if(
#ifdef RAY2DREAM_CRANELIFT
        false && // persistent savestate compatibility is not validated for this backend
#endif
        !interpret_all && !replay_all && !replay_self_check && replay_only.empty()) sys.checkpoint=[&]() {
        const auto frame=sys.spg.frames();
        if(auto_save && !did_save && frame>=auto_save) { did_save=true;state_request=1; }
        if(auto_load && !did_load && frame>=auto_load) { did_load=true;state_request=2; }
        if(!state_request) return false;
        const int request=std::exchange(state_request,0);
        const auto path=state_dir/("slot"+std::to_string(state_slot)+".r2state");
        const auto notify=[&](const std::string& msg) {
            std::printf("Ray2Dream state: %s (%s) frame=%llu PC=%08x\n",msg.c_str(),path.string().c_str(),(unsigned long long)sys.spg.frames(),sys.ctx.pc); std::fflush(stdout);
#ifdef DREAM_WITH_RENDERER
            if(live) live->notify(msg);
#endif
        };
        try {
            if(request==1) { state_codec.save(path); notify("STATE SAVED SLOT "+std::to_string(state_slot)); }
            else { state_codec.load(path); if(reset_audio) reset_audio();
                // The diagnostic budget is a session budget, not the age of a restored game.
                if(!auto_load) { limit_cycles_origin=sys.ctx.cycles; limit_frames_origin=sys.spg.frames(); }
                sdk_last_render_frame=sys.spg.frames(); sdk_seen_frame=~0ull;
                sdk_last_render_count=pvr.renders; sdk_stall_reported=false;
                pointer_seen_frame=~0ull;pointer_root_seen=pointer_slots_seen=false;
                pointer_events=engine_events=0;last_mode=last_error=last_detail=~0u;
                engine_backtraces=0;
#ifdef DREAM_WITH_RENDERER
                if(live) live->reset_after_state();
#endif
                notify("STATE LOADED SLOT "+std::to_string(state_slot));
            }
        } catch(const std::exception& e) { std::fprintf(stderr,"Ray2Dream state: %s\n",e.what());notify("STATE ERROR SLOT "+std::to_string(state_slot));return false; }
#ifdef DREAM_WITH_RENDERER
        pacer.reset(std::chrono::steady_clock::now(),sys.ctx.cycles);
#endif
        return request==2;
    };
#ifdef RAY2DREAM_CRANELIFT
    std::printf("Experimental Cranelift backend: save states disabled; native slice limit=%zu (0=interactive)\n",native_slice_limit);
#else
    std::printf("F5 saves state, F8 loads state, F6/F7 select slot, hold F4 for fast forward\n");
#endif
    const char* stop = "returned from the entry function";
    int rc = 0;
    const auto t0 = std::chrono::steady_clock::now();
#ifdef RAY2DREAM_CRANELIFT
    struct NativeDiagnostics {
        size_t prepared=0,generated=0,reused=0,blocks=0,services=0,discoveries=0,slices=0,redirects=0;
        bool incomplete=false,in_slice=false;
        ray2dream::cranelift::MultiPlan::ExceptionStats irq;
        ray2dream::cranelift::NativeProfile profile;
        uint64_t lookup_hits=0,lookup_misses=0;
    } native_diag;
    std::string native_failure;
#endif
    try {
#ifdef RAY2DREAM_CRANELIFT
        {
            using namespace ray2dream::cranelift;
            Api api(nullptr);
            api.profile_enabled=profile_native;
            api.lookup_cache_enabled=!reference_lookup;
            MultiPlan plan(api,true);
            // Capture counters before plan/Api destruction, including typed device stops.
            struct Collect {
                NativeDiagnostics& d;Api& api;MultiPlan& plan;
                ~Collect(){
                    d.prepared=plan.compilations();d.generated=api.pool_compilations();
                    d.reused=api.pool_hits();d.incomplete|=d.in_slice;
                    d.irq=plan.exception_stats();d.profile=api.profile;
                    d.lookup_hits=api.lookup_cache_hits;d.lookup_misses=api.lookup_cache_misses;
                }
            } collect{native_diag,api,plan};
            const BootImage image{cfg.load_address,cfg.entry,bytes.size()/2};
            if(bytes.empty()||(bytes.size()&1u))throw std::runtime_error("invalid boot image size");
            prepare_boot_plan(plan,sys,image,boot_plan_config(cfg,image));
            const uint32_t end=sys.ctx.pr;
            // Each slice has a bounded dispatch/discovery budget. On a nonlocal
            // return, the next slice resumes at the new PC, not the old C++ frame.
            bool returned=false;
            while(!native_slice_limit||native_diag.slices<native_slice_limit){
                ++native_diag.slices;native_diag.in_slice=true;
                auto result=run_boot_probe(plan,sys,bios,end,4096,64);
                native_diag.in_slice=false;
                if(result.redirected){
                    ++native_diag.redirects;native_diag.incomplete=true;
                    if(result.redirect_pc==end){returned=true;break;}
                    continue;
                }
                native_diag.blocks+=result.dispatch.blocks;
                native_diag.services+=result.dispatch.services;
                native_diag.discoveries+=result.dispatch.discoveries;
                if(result.dispatch.stop==MultiPlan::Stop::ReachedEnd){returned=true;break;}
                if(result.dispatch.stop==MultiPlan::Stop::Budget||
                   result.dispatch.stop==MultiPlan::Stop::DiscoveryLimit)continue;
                char reason[192];
                std::snprintf(reason,sizeof reason,"Cranelift dispatch stopped at PC %08x, reason %s, native status %d",
                    sys.ctx.pc,stop_name(result.dispatch.stop),result.dispatch.native_status);
                throw std::runtime_error(reason);
            }
            if(!returned){stop="Cranelift diagnostic slice limit";rc=3;}
            std::printf("Cranelift compiled blocks: %zu\n",plan.compilations());
        }
#else
#ifdef DREAM_DEV_INTERPRETER
        if (interpret_all) {
            // Everything interpreted: the translated code is never entered, so a divergence
            // between this run and the translated one points at the emitter.
            dream::devinterp::Options iopt;
            iopt.call_translated = false;
            iopt.native_lo = dream::hle::Bios::kHookSystem;
            iopt.native_hi = dream::hle::Bios::kHookGd2 + 2;
            sys.interpret_all = true;
            sys.ctx.pc = cfg.entry;
            // A cooperative task switch abandons the guest context it was running in: rte()
            // throws NonLocalReturn past every host frame between there and here. run_guest()
            // drives that loop for translated code, and this path does not go through it, so
            // until now the first task switch under --interpret reached terminate -- and the
            // handler below could not have caught it either, NonLocalReturn being a plain struct
            // rather than a std::exception. Resuming an interpreted context needs nothing more
            // than interpreting from the new PC; there is no entry point to re-enter.
            for (;;) {
                try {
                    dream::devinterp::run(sys.ctx, sys.memory, 0, iopt, nullptr);
                    break;
                } catch (const dream::sh4::NonLocalReturn& n) {
                    if (n.pc == 0)
                        break;  // the return_to this run was started with
                    sys.ctx.pc = n.pc;
                }
            }
        } else
#endif
        {
            (void)interpret_all;
            (void)entry;
            dream::sh4::run_guest(sys.ctx, sys.memory, cfg.entry);
        }
#endif
    } catch (const StopRun& s) {
        stop = s.why;
    } catch (const std::exception& e) {
        stop = "fault";
#ifdef RAY2DREAM_CRANELIFT
        native_failure=e.what();
#endif
        std::fprintf(stderr, "fault: %s (hooks at fault: %p, system: %p)\n", e.what(),
                     static_cast<void*>(dream::sh4::hooks()), static_cast<void*>(&sys));
        rc = 1;
    }
    const double host_s =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
#ifdef DREAM_DEV_INTERPRETER
    if (dream::devinterp::replay()) {
        dream::devinterp::set_replay(nullptr);
        std::printf(
            "replay: %llu calls compared, %llu skipped (device writes %llu, interrupts %llu, "
            "non-local returns %llu, too long %llu), %zu disagreements\n",
            static_cast<unsigned long long>(replay.compared),
            static_cast<unsigned long long>(replay.skipped_device + replay.skipped_interrupt +
                                            replay.skipped_nonlocal + replay.skipped_too_long),
            static_cast<unsigned long long>(replay.skipped_device),
            static_cast<unsigned long long>(replay.skipped_interrupt),
            static_cast<unsigned long long>(replay.skipped_nonlocal),
            static_cast<unsigned long long>(replay.skipped_too_long), replay.divergences().size());
        std::printf(
            "replay: %llu calls entered in a floating-point mode the emitter did not "
            "compile for, in %zu functions\n",
            static_cast<unsigned long long>(replay.mode_mismatches),
            replay.mode_mismatch_functions.size());
        for (std::uint32_t f : replay.mode_mismatch_functions) std::printf("  fn_%08x\n", f);
        for (const auto& d : replay.divergences())
            std::printf("  fn_%08x: %s\n", d.function, d.what.c_str());
    }
#endif
#ifdef DREAM_WITH_AUDIO
    if (sink.is_open()) {
        sink.flush();
        std::printf("audio: %llu stereo frames generated, %llu blocks submitted, %llu stereo frames dropped, %u still queued\n",
                    static_cast<unsigned long long>(sink.pushed),
                    static_cast<unsigned long long>(sink.blocks),
                    static_cast<unsigned long long>(sink.dropped), sink.queued_samples());
    }
#endif
    if (hash_file) {
        std::fprintf(hash_file, "%llu %llu %016llx %llu\n",
                     static_cast<unsigned long long>(sys.spg.frames()),
                     static_cast<unsigned long long>(sys.ctx.cycles),
                     static_cast<unsigned long long>(sys.memory.write_hash),
                     static_cast<unsigned long long>(sys.memory.writes_hashed));
        std::fclose(hash_file);
        std::printf("wrote %s: %llu writes hashed\n", write_hash.c_str(),
                    static_cast<unsigned long long>(sys.memory.writes_hashed));
    }
    if (log_file) {
        std::fclose(log_file);
        std::printf("wrote %s\n", write_log.c_str());
    }
#ifdef DREAM_WITH_RENDERER
    if (live) {
        if(live->aspect_probe.sample_count()) {
            if(FILE* f=std::fopen("aspect-candidates.txt","w")) { live->aspect_probe.report(f); std::fclose(f); }
        }
        std::printf("Ray2Dream timing: host=%.3fs render=%.3fs present=%.3fs pacing=%.3fs remaining=%.3fs\n",host_s,render_wall_s,present_wall_s,pace_wall_s,host_s-render_wall_s-present_wall_s-pace_wall_s);
        const auto& pt=live->window.present_timing();
        std::printf("Ray2Dream present detail: poll=%.3fs upload=%.3fs fence=%.3fs acquire=%.3fs submit=%.3fs queue_present=%.3fs; attempts=%llu submits=%llu calls=%llu; coalesced=%llu enabled=%d\n",live->poll_wall,live->upload_wall,pt.fence,pt.acquire,pt.submit,pt.queue_present,
            static_cast<unsigned long long>(pt.attempts),static_cast<unsigned long long>(pt.submits),static_cast<unsigned long long>(pt.presents),static_cast<unsigned long long>(live->coalesced),int(live->coalesce_present));
        std::printf("Ray2Dream scanout: strict=%d second_target=%d older_target_vblanks=%llu\n", int(live->strict_scanout), int(live->second_ready), static_cast<unsigned long long>(live->older_target_selected));
        if(live->adaptive_resolution) std::printf("Ray2Dream adaptive resolution: %llu target changes, %llu allocation failures, final %ux%u\n",static_cast<unsigned long long>(live->resolution_changes),static_cast<unsigned long long>(live->resolution_failures),live->offscreen.width(),live->offscreen.height());
        std::printf("Ray2Dream pixel sort: enabled=%d auto_attempts=%llu presort=%llu unknown_or_fallback=%llu fallback_redraws=%llu\n",int(live->renderer.oit_enabled()),static_cast<unsigned long long>(live->renderer.oit_frames),static_cast<unsigned long long>(live->renderer.oit_presort),static_cast<unsigned long long>(live->renderer.oit_unknown),static_cast<unsigned long long>(live->renderer.oit_fallbacks));
        std::printf("Ray2Dream shadows: enabled=%d supported_draws=%llu unsupported_draws=%llu triangles=%llu\n",int(live->geometry.shadows_enabled),static_cast<unsigned long long>(live->renderer.shadow_frames),static_cast<unsigned long long>(live->renderer.shadow_unsupported),static_cast<unsigned long long>(live->renderer.shadow_triangles));
        std::printf("Ray2Dream upload path: GPU=%llu CPU=%llu enabled=%d\n", static_cast<unsigned long long>(live->gpu_uploads), static_cast<unsigned long long>(live->cpu_uploads), int(live->gpu_present));
        std::printf("Ray2Dream pacing: %llu late rebases, %.3fs wall-clock lag discarded\n", static_cast<unsigned long long>(pacing_rebases), pacing_rebased_s);
        std::printf(
            "window: %llu frames drawn (%llu with a background plane), %llu presented (%llu "
            "decoded from video memory), %llu written back; textures %u decoded, %u failed, %u "
            "overwritten by a render, %llu palette changes\n",
            static_cast<unsigned long long>(live->rendered),
            static_cast<unsigned long long>(live->backgrounds),
            static_cast<unsigned long long>(live->presented),
            static_cast<unsigned long long>(live->decoded_frames),
            static_cast<unsigned long long>(live->written_back), live->renderer.textures().decoded,
            live->renderer.textures().failed, live->renderer.textures().overwritten,
            static_cast<unsigned long long>(live->palette_changes));
        std::printf("Ray2Dream texture cache: %u guest VRAM refreshes, %u hits\n", live->renderer.textures().refreshed, live->renderer.textures().hits);
        if (live->have_frame)
            std::printf("window: last shown %s\n", live->shown.describe().c_str());
        // Vulkan objects are destroyed now rather than at scope exit, while everything they were
        // created from is still alive.
        live.reset();
    }
#endif
    if (!dump_vram.empty()) {
        if (FILE* f = std::fopen(dump_vram.c_str(), "wb")) {
            std::fwrite(sys.memory.vram(), 1, dream::mem::DcMemory::kVramSize, f);
            std::fclose(f);
            std::printf("wrote %s: %u bytes of video memory\n", dump_vram.c_str(),
                        dream::mem::DcMemory::kVramSize);
        }
        // The PVR register block carries palette memory (at +0x1000) and its format.
        const std::string regs_path = dump_vram + ".regs";
        if (FILE* f = std::fopen(regs_path.c_str(), "wb")) {
            for (std::uint32_t off = 0; off < 0x2000; off += 4) {
                const std::uint32_t w = pvr.reg(off);
                std::fwrite(&w, 4, 1, f);
            }
            std::fclose(f);
        }
    }
    if (!dump_aram.empty()) {
        if (FILE* f = std::fopen(dump_aram.c_str(), "wb")) {
            std::fwrite(sys.memory.aram(), 1, dream::mem::DcMemory::kAramSize, f);
            std::fclose(f);
        }
    }
    {
        std::vector<std::pair<std::uint64_t, std::uint32_t>> top;
        for (const auto& [pc, n] : arm_pcs) top.push_back({n, pc});
        std::sort(top.rbegin(), top.rend());
        std::printf("ARM7 pc histogram (per sample tick):");
        for (std::size_t i = 0; i < top.size() && i < 12; ++i)
            std::printf(" %08x:%llu", top[i].second, static_cast<unsigned long long>(top[i].first));
        std::printf("\n");
    }
    if (!wav.empty()) {
        if (FILE* f = std::fopen(wav.c_str(), "wb")) {
            const std::uint32_t data_bytes = static_cast<std::uint32_t>(pcm.size() * 2);
            auto put32 = [&](std::uint32_t v) {
                const unsigned char b[4] = {
                    static_cast<unsigned char>(v), static_cast<unsigned char>(v >> 8),
                    static_cast<unsigned char>(v >> 16), static_cast<unsigned char>(v >> 24)};
                std::fwrite(b, 1, 4, f);
            };
            auto put16 = [&](std::uint32_t v) {
                const unsigned char b[2] = {static_cast<unsigned char>(v),
                                            static_cast<unsigned char>(v >> 8)};
                std::fwrite(b, 1, 2, f);
            };
            std::fwrite("RIFF", 1, 4, f);
            put32(36 + data_bytes);
            std::fwrite("WAVEfmt ", 1, 8, f);
            put32(16);
            put16(1);      // PCM
            put16(2);      // stereo
            put32(44100);  // rate
            put32(44100 * 4);
            put16(4);
            put16(16);
            std::fwrite("data", 1, 4, f);
            put32(data_bytes);
            for (std::int16_t v : pcm) put16(static_cast<std::uint16_t>(v));
            std::fclose(f);
            std::printf("wrote %s: %zu frames (%.1f s)\n", wav.c_str(), pcm.size() / 2,
                        static_cast<double>(pcm.size() / 2) / 44100.0);
        }
    }
    std::string text = report_text(sys, bios, pvr, stop, host_s, bytes, cfg.link_address,
                                   maple, pad_ptr, card_ptr, aica, g2, sysblock, dmac);
#ifdef RAY2DREAM_CRANELIFT
    char native_summary[1024];
    std::snprintf(native_summary,sizeof native_summary,
        "\n[Cranelift native diagnostics]\n"
        "bridge_abi=7 prepared_entries=%zu unique_generated=%zu pool_hits=%zu\n"
        "completed_slice_blocks=%zu completed_slice_services=%zu completed_slice_discoveries=%zu\n"
        "slices=%zu slice_limit=%zu nonlocal_returns=%zu incomplete_counts=%u\n"
        "last_synchronized_pc=%08x pr=%08x cycles=%llu\n"
        "legacy_interpreter_runs=%llu legacy_interpreted_instructions=%llu\n"
        "persistent_native_cache=disabled\n",
        native_diag.prepared,native_diag.generated,native_diag.reused,native_diag.blocks,
        native_diag.services,native_diag.discoveries,native_diag.slices,native_slice_limit,native_diag.redirects,
        unsigned(native_diag.incomplete||sys.interrupts_delivered||sys.traps_taken),sys.ctx.pc,sys.ctx.pr,
        static_cast<unsigned long long>(sys.ctx.cycles),
        static_cast<unsigned long long>(sys.interpreter_runs),
        static_cast<unsigned long long>(sys.interpreted_instructions));
    text+=native_summary;
    char irq_summary[512];
    const auto& irq=native_diag.irq;
    std::snprintf(irq_summary,sizeof irq_summary,
        "exception_frames_started=%llu exception_frames_returned=%llu completed_exception_blocks=%llu completed_exception_services=%llu\n"
        "max_completed_exception_work=%llu max_completed_exception_entry=%08x max_completed_exception_cycles=%llu\n",
        static_cast<unsigned long long>(irq.started),static_cast<unsigned long long>(irq.returned),
        static_cast<unsigned long long>(irq.blocks),static_cast<unsigned long long>(irq.services),
        static_cast<unsigned long long>(irq.max_work),irq.max_work_entry,
        static_cast<unsigned long long>(irq.max_cycles));
    text+=irq_summary;
    text+=std::string("native_lookup=")+(reference_lookup?"reference_tree\n":"direct_mapped_4096\n");
    if(profile_native){
        text+="lookup_cache_hits="+std::to_string(native_diag.lookup_hits)+" lookup_cache_misses="+std::to_string(native_diag.lookup_misses)+"\n";
        const auto& p=native_diag.profile;const auto& s=p.totals;
        char profile_summary[768];
        std::snprintf(profile_summary,sizeof profile_summary,
            "\n[Cranelift sampled host timings]\n"
            "sample_interval=%llu block_lookup_attempts=%llu completed_samples=%llu\n"
            "sample_lookup_signature_ns=%llu sample_pack_ns=%llu sample_native_inclusive_ns=%llu sample_sync_fenv_ns=%llu\n"
            "sample_bus_calls=%llu sample_bus_inclusive_ns=%llu\n"
            "compiler_calls=%llu compiler_total_ns=%llu\n",
            static_cast<unsigned long long>(p.interval),static_cast<unsigned long long>(p.attempts),
            static_cast<unsigned long long>(p.samples),static_cast<unsigned long long>(s.lookup_ns),
            static_cast<unsigned long long>(s.pack_ns),static_cast<unsigned long long>(s.native_ns),
            static_cast<unsigned long long>(s.sync_ns),static_cast<unsigned long long>(s.bus_calls),
            static_cast<unsigned long long>(s.bus_ns),static_cast<unsigned long long>(p.compile_calls),
            static_cast<unsigned long long>(p.compile_ns));
        text+=profile_summary;
        text+="Timing note: sampled bus time is included in native time; polling, BIOS and renderer work outside sampled blocks are not timed separately. Clock overhead is included.\n";
    }
    text+=std::string("diagnostic_first_ta=")+(diagnose_boot?"1\n":"0\n");
    text+=std::string("volatile_vmu=")+((diagnose_boot||synthetic_ta)?"1\n":"0\n");
    if(!native_failure.empty())text+="native_failure="+native_failure+"\n";
#endif
    std::fputs(text.c_str(), stdout);
    {
        const std::string rel = suggest_relocations(sys, bytes, cfg.link_address, cfg.load_address,
                                                    ipbin, cfg.relocations);
        if (!rel.empty())
            std::printf(
                "run-time copies of image code below the load address (candidate relocations):\n%s",
                rel.c_str());
        const std::string entries =
            suggest_entries(sys, cfg.link_address, bytes.size(), cfg.extra_functions);
        if (!suggest_config.empty()) {
            // One file, both halves, in the order they go into the TOML. Written even when empty
            // apart from a note, because "the run found nothing to add" is an answer and an
            // absent file is not.
            if (FILE* f = std::fopen(suggest_config.c_str(), "wb")) {
                std::fprintf(f, "# Suggested by %s from a run that stopped: %s.\n", argv[0], stop);
                if (entries.empty() && rel.empty())
                    std::fprintf(f,
                                 "# Nothing to add: every call target this run reached was "
                                 "already translated.\n");
                if (!entries.empty())
                    std::fputs(entries.c_str(), f);
                if (!rel.empty()) {
                    std::fprintf(f,
                                 "\n# Regions the program copied out of the image and ran from "
                                 "somewhere else.\n");
                    std::fputs(rel.c_str(), f);
                }
                std::fclose(f);
                std::printf("wrote %s: %s\n", suggest_config.c_str(),
                            entries.empty() && rel.empty()
                                ? "nothing to add"
                                : "config to paste into the game's TOML, then rebuild");
            } else {
                std::fprintf(stderr, "cannot write %s\n", suggest_config.c_str());
            }
        } else if (!entries.empty()) {
            std::printf(
                "call targets discovery never reached (--suggest-config FILE writes this "
                "as TOML):\n%s",
                entries.c_str());
        }
    }
    if (!flash_dump.empty()) {
        std::ofstream o(flash_dump, std::ios::binary);
        o.write(reinterpret_cast<const char*>(sys.memory.flash()), dream::hle::Flash::kSize);
    }
    if (!dump.empty()) {  // --dump ADDR:LEN: hex dump of guest memory at stop
        const auto colon = dump.find(':');
        const std::uint32_t da =
            static_cast<std::uint32_t>(std::strtoul(dump.substr(0, colon).c_str(), nullptr, 0));
        const std::uint32_t dl =
            static_cast<std::uint32_t>(std::strtoul(dump.substr(colon + 1).c_str(), nullptr, 0));
        for (std::uint32_t i = 0; i < dl; i += 16) {
            std::printf("%08x:", da + i);
            for (std::uint32_t j = 0; j < 16 && i + j < dl; j += 4)
                std::printf(" %08x", sys.memory.read32(da + i + j));
            std::printf("\n");
        }
    }
    if (!scif.transmitted.empty())
        std::printf("serial output (%zu bytes):\n%s\n", scif.transmitted.size(),
                    scif.transmitted.c_str());
    if (!sample_file.empty()) {
        std::ofstream o(sample_file);
        for (const auto& smp : samples) {
            char line[128];
            std::snprintf(line, sizeof line, "%llu %08x %08x %08x %08x %08x\n",
                          static_cast<unsigned long long>(smp.cycles), smp.pc, smp.r15, smp.r10,
                          smp.sr, smp.pr);
            o << line;
        }
    }
    if (!samples.empty() && sample_file.empty()) {
        std::printf("samples (first 40):\n");
        for (std::size_t i = 0; i < std::min<std::size_t>(samples.size(), 40); ++i)
            std::printf("  %12llu pc %08x r15 %08x r10 %08x sr %08x pr %08x\n",
                        static_cast<unsigned long long>(samples[i].cycles), samples[i].pc,
                        samples[i].r15, samples[i].r10, samples[i].sr, samples[i].pr);
        std::printf("samples (last %zu):\n", std::min<std::size_t>(samples.size(), 24));
        for (std::size_t i = samples.size() > 24 ? samples.size() - 24 : 0; i < samples.size(); ++i)
            std::printf("  %12llu pc %08x r15 %08x r10 %08x sr %08x pr %08x\n",
                        static_cast<unsigned long long>(samples[i].cycles), samples[i].pc,
                        samples[i].r15, samples[i].r10, samples[i].sr, samples[i].pr);
    }
    if (!report.empty()) {
        std::ofstream o(report);
        o << text;
    }
    if (stop_on_ta && !reached_ta && rc == 0)
        rc = 1;
#ifdef RAY2DREAM_CRANELIFT
    if(synthetic_budget){
        const bool ok=rc==3&&native_diag.slices==2&&native_diag.blocks==8192&&
            native_diag.generated==1&&sys.ctx.pc==0x8c010000u&&sys.ctx.cycles>0&&
            sys.interpreter_runs==0&&sys.interpreted_instructions==0&&sys.memory.faults().total()==0;
        std::printf("FULL_RUNTIME_BUDGET=%s slices=%zu blocks=%zu\n",ok?"PASS":"FAIL",native_diag.slices,native_diag.blocks);
        return ok?0:1;
    }
    if(synthetic_ta){
        const bool ok=rc==0&&reached_ta&&!std::strcmp(stop,"first TA FIFO data")&&
            sys.ctx.pc==0x8c010020u&&sys.ctx.r[0]==0&&sys.memory.faults().total()==0&&
            sys.interpreter_runs==0&&sys.interpreted_instructions==0&&native_diag.incomplete;
        std::printf("FULL_RUNTIME_TA=%s PC=%08x R0=%08x\n",ok?"PASS":"FAIL",sys.ctx.pc,sys.ctx.r[0]);
        return ok?0:1;
    }
    if(synthetic_runtime){
        const bool ok=rc==0&&sys.ctx.pc==0xac00043c&&sys.ctx.r[0]==0x17fd11dbu&&
            sys.memory.faults().total()==0&&sys.interpreter_runs==0&&
            sys.interpreted_instructions==0;
        std::printf("FULL_RUNTIME_SYNTHETIC=%s PVR_ID=%08x PC=%08x\n",
            ok?"PASS":"FAIL",sys.ctx.r[0],sys.ctx.pc);
        return ok?0:1;
    }
#endif
    return rc;
}
