// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <chrono>
#include <cstdint>

namespace ray2dream {
// Owned by the vblank callback. Keep short scheduling jitter recoverable, but
// never rush through seconds of guest time after a long host-side stall.
class RealtimePacer {
public:
    using Clock = std::chrono::steady_clock;
    using Duration = Clock::duration;
    using Time = Clock::time_point;
    explicit RealtimePacer(Time started) : origin_(started) {}
    void pause(Duration d) { origin_ += d; }
    void reset(Time now, std::uint64_t cycles) { origin_=now-std::chrono::duration_cast<Duration>(std::chrono::duration<double>(double(cycles)/200e6)); }
    Duration delay(Time now, std::uint64_t guest_cycles) {
        const auto guest = std::chrono::duration_cast<Duration>(
            std::chrono::duration<double>(static_cast<double>(guest_cycles) / 200e6));
        const auto target = origin_ + guest;
        if (now - target > std::chrono::milliseconds(50)) {
            origin_ += now - target;
            rebased_ += now - target;
            ++rebases_;
            return Duration::zero();
        }
        if (target > now && target - now < std::chrono::seconds(1)) return target - now;
        return Duration::zero();
    }
    std::uint64_t rebases() const { return rebases_; }
    Duration rebased() const { return rebased_; }
private:
    Time origin_;
    Duration rebased_{};
    std::uint64_t rebases_ = 0;
};
}
