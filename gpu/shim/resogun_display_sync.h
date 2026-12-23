// SPDX-License-Identifier: GPL-2.0-or-later
// Keeping the game's 60 pictures a second in step with the display, apart from the threads that do it
// (videoout/driver.cpp) so that tests/test_display_sync.cpp can check it.
#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <optional>

namespace ResogunDisplaySync {

using Clock = std::chrono::steady_clock;
using ns = std::chrono::nanoseconds;

/// The vblank on a display N times as fast (240 Hz at 60) runs on the timer, whose rate is never quite
/// the display's: the pictures drifted ~0.08 ms a second through its 4.2 ms refreshes, and once a minute
/// one stayed a refresh more or less. So the timer is steered to keep its ticks at the same place in a
/// refresh. It is not replaced by waiting for the refreshes: with variable refresh (G-Sync, FreeSync)
/// they follow our pictures, and waiting for each other slowed the game (120 Hz G-Sync: 97 FPS;
/// 240 Hz: ticks 21 ms apart). There, and while the screen changes modes, nothing is steered, and
/// nothing needs to be: a picture is shown when it comes.
class Steering {
public:
    static constexpr int Samples = 6; ///< refreshes looked at in one go
    static constexpr ns Slowest{50000}; ///< most a tick is moved by: 3 ms a second, 0.3 % of a frame

    explicit Steering(ns refresh_) : refresh{refresh_} {}

    /// The time of a refresh from the moments a thread saw a few in a row (each a little late), or
    /// nothing when they did not come at the display's own rate.
    std::optional<Clock::time_point> Refresh(const std::array<Clock::time_point, Samples>& seen) const {
        auto first = seen[0];
        for (int i = 1; i < Samples; ++i) {
            const ns gap = seen[i] - seen[i - 1];
            if (gap < refresh * 7 / 8 || gap > refresh * 9 / 8) return std::nullopt;
            first = std::min(first, seen[i] - i * refresh);
        }
        return first;
    }

    /// How much later the next tick should come than the timer has it, for one that came at `tick`,
    /// with the display's refreshes at `at` and every whole refresh from there: a quarter of a refresh
    /// after one, where neither the timer's jitter nor the picture's own work gets near the next.
    ns Move(Clock::time_point tick, Clock::time_point at) const {
        ns off = (tick - at - refresh / 4) % refresh;
        if (off > refresh / 2) off -= refresh;
        if (off < -refresh / 2) off += refresh;
        return std::clamp(-off / 8, -Slowest, Slowest);
    }

private:
    ns refresh;
};

} // namespace ResogunDisplaySync
