// SPDX-License-Identifier: GPL-2.0-or-later
// Keeping the game's 60 pictures a second in step with the display, apart from the threads that do it
// (videoout/driver.cpp) so that tests/test_display_sync.cpp can check it.
#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <optional>

namespace ResogunDisplaySync {

using Clock = std::chrono::steady_clock;
using ns = std::chrono::nanoseconds;

/// How many refreshes of a display at `display` Hz make one vblank at `hz`: 1 within 0.5 Hz, N (2 to 4)
/// when the display runs within 0.5 Hz a refresh of N times the rate, else 0.
inline int Multiple(double display, double hz) {
    if (display <= 0 || hz <= 0) return 0;
    const int n = int(display / hz + 0.5);
    return n >= 1 && n <= 4 && std::abs(display - n * hz) < 0.5 * n ? n : 0;
}

/// The display the window is on, for the vblank to keep step with: moved from a 60 Hz display to a 240 Hz
/// one, a vblank that went on waiting for the refreshes ran the game at 52 pictures a second.
class Screen {
public:
    /// Whether the vblank has to be set up anew for a display at `display` Hz, 0 when that is not known
    /// (just now: the one before counts).
    bool Changed(double display) {
        if (display <= 0 || display == rate) return false;
        rate = display;
        return true;
    }
    double Rate() const {
        return rate;
    }

private:
    double rate = 0;
};

/// The vblank on a display N times as fast (240 Hz at 60) that does not keep its own rate, or is not yet
/// known to (Steady), runs on the timer, whose rate is never quite the display's: the pictures drifted ~0.08 ms a second through its 4.2 ms refreshes, and once a minute
/// one stayed a refresh more or less. So the timer is steered to keep its ticks at the same place in a
/// refresh. It is not replaced by waiting for the refreshes there: with variable refresh (G-Sync, FreeSync)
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

/// Whether a display N times as fast keeps its own rate, from a look at it four times a second. One that
/// does is waited for (WaitTick): the timer has to stay clear of the refresh, a quarter of one after it, and
/// at 120 Hz that left a picture 6.1 ms to come with the next one instead of 8.2. On one player's PC
/// up to a fifth of them came a refresh late.
class Steady {
public:
    /// After a look that found the display's own rate or not: two seconds of them for yes, two in a row for no.
    bool Look(bool own_rate) {
        yes = own_rate ? yes + 1 : 0;
        no = own_rate ? 0 : no + 1;
        if (yes >= 8) steady = true;
        if (no >= 2) steady = false;
        return steady;
    }

private:
    int yes = 0, no = 0;
    bool steady = false;
};

/// Waits for the refresh that ends the vblank begun at `last`, on a display with `refreshes` of them a
/// vblank; `wait` waits for the next one. False when there was none to wait for: the timer keeps the rate.
template <typename Wait, typename Now>
bool WaitTick(Clock::time_point last, ns period, int refreshes, Wait&& wait, Now&& now) {
    bool tick = wait();
    for (int i = 1; tick && i < refreshes && now() - last < period - period / (2 * refreshes); ++i) {
        tick = wait();
    }
    return tick && now() - last >= period / 2;
}

/// Whether waiting for the refreshes slows the game, which it does when they follow our pictures and still
/// look like the display's own rate (each picture shown twice): 2 % over twice 240 vblanks in a row.
class Slowed {
public:
    bool Tick(Clock::time_point at, ns period) {
        if (count++ == 0) {
            first = at;
            return false;
        }
        if (count <= Ticks) return false;
        slow = at - first > period * Ticks * 51 / 50 ? slow + 1 : 0;
        count = 1;
        first = at;
        return slow >= 2;
    }
    /// The vblank was not one of the display's refreshes: counted anew.
    void Reset() {
        count = slow = 0;
    }

private:
    static constexpr int Ticks = 240;
    int count = 0, slow = 0;
    Clock::time_point first{};
};

} // namespace ResogunDisplaySync
