// SPDX-License-Identifier: GPL-2.0-or-later
// Keeping step with the display (gpu/shim/resogun_display_sync.h): steering the timer on a display with a
// steady rate, and leaving it alone on one without.
#include <cassert>
#include <cstdio>

#include "../gpu/shim/resogun_display_sync.h"

using namespace ResogunDisplaySync;
using namespace std::chrono_literals;

namespace {

constexpr ns Refresh = 4166667ns; // 240 Hz
using Seen = std::array<Clock::time_point, Steering::Samples>;

Seen From(Clock::time_point first, ns gap) {
    Seen seen;
    for (int i = 0; i < Steering::Samples; ++i) seen[i] = first + i * gap;
    return seen;
}

void TestRefresh() {
    const Steering steering{Refresh};
    const Clock::time_point t{1h};
    assert(steering.Refresh(From(t, Refresh)) == t);
    // Seen a little late, each by another amount: the earliest counts.
    Seen late = From(t, Refresh);
    late[0] += 300us;
    late[1] += 40us;
    late[2] += 200us;
    late[5] += 90us;
    assert(steering.Refresh(late) == t);
    // Variable refresh: at the game's 60 pictures, at the display's slowest, or anything in between.
    assert(!steering.Refresh(From(t, 16667us)));
    assert(!steering.Refresh(From(t, 20600us)));
    assert(!steering.Refresh(From(t, 5500us)));
    Seen one = From(t, Refresh);
    one[5] += 2ms;
    assert(!steering.Refresh(one));
    // No display to wait for: the calls return at once.
    assert(!steering.Refresh(From(t, 1us)));
}

// Ticks on a timer that is `drift` a tick off the display's rate and up to `jitter` late: where in a
// refresh they land after `settle` ticks, for ten minutes.
void Follow(ns start, ns drift, ns jitter, int settle) {
    const Steering steering{Refresh};
    const Clock::time_point display{1h};
    Clock::time_point due = display + start;
    unsigned random = 1;
    ns least = Refresh, most = 0ns, fastest = 1h, slowest = 0ns;
    for (int i = 0; i < 36000 + settle; ++i) {
        random = random * 1103515245u + 12345u;
        const auto tick = due + jitter * int((random >> 16) % 1000) / 1000;
        const ns move = steering.Move(tick, display);
        const ns step = 4 * Refresh + drift + move;
        due += step;
        fastest = std::min(fastest, step);
        slowest = std::max(slowest, step);
        if (i < settle) continue;
        const ns at = (tick - display) % Refresh;
        least = std::min(least, at);
        most = std::max(most, at);
    }
    std::printf("steered from %.2f ms: %.2f to %.2f ms after a refresh, ticks %.3f to %.3f ms\n", start.count() / 1e6,
                least.count() / 1e6, most.count() / 1e6, fastest.count() / 1e6, slowest.count() / 1e6);
    // Never near a refresh, and never a tick the game could feel.
    assert(least > 300us && most < Refresh * 3 / 4);
    assert(fastest >= 4 * Refresh + drift - Steering::Slowest && slowest <= 4 * Refresh + drift + Steering::Slowest);
}

void TestMove() {
    const Steering steering{Refresh};
    const Clock::time_point at{1h};
    assert(steering.Move(at + Refresh / 4, at) == 0ns);
    assert(steering.Move(at + Refresh / 4 + 1000 * Refresh, at) == 0ns);
    assert(steering.Move(at + Refresh / 4 + 80us, at) == -10us && steering.Move(at + Refresh / 4 - 80us, at) == 10us);
    // The shorter way round, and before the refresh that was seen as well as after it.
    assert(steering.Move(at, at) == Steering::Slowest && steering.Move(at + Refresh / 2, at) == -Steering::Slowest);
    assert(steering.Move(at + Refresh - 100us, at) == Steering::Slowest);
    assert(steering.Move(at - 10 * Refresh + Refresh / 4 + 80us, at) == -10us);
    // From anywhere, with the drift measured (0.08 ms a second) and ten times that, and a timer up to 0.5 ms late.
    for (const ns start : {0ns, 900000ns, 2000000ns, 3200000ns, 4100000ns}) {
        for (const ns drift : {0ns, 1333ns, -1333ns, 13333ns, -13333ns}) Follow(start, drift, 500us, 120);
    }
}

void TestMultiple() {
    // The rates displays really give, for the game's 60 a second.
    assert(Multiple(59.94, 60) == 1 && Multiple(59.997, 60) == 1 && Multiple(60, 60) == 1);
    assert(Multiple(119.88, 60) == 2 && Multiple(179.99, 60) == 3 && Multiple(239.76, 60) == 4 && Multiple(240, 60) == 4);
    // No whole number of refreshes, too many, or not known: the timer alone.
    assert(!Multiple(50, 60) && !Multiple(75, 60) && !Multiple(144, 60) && !Multiple(165, 60) && !Multiple(360, 60));
    assert(!Multiple(0, 60) && !Multiple(60, 0));
}

void TestScreen() {
    Screen screen;
    assert(!screen.Changed(0) && screen.Rate() == 0);        // nothing known yet
    assert(screen.Changed(59.997) && screen.Rate() == 59.997);
    for (int i = 0; i < 100; ++i) assert(!screen.Changed(59.997));
    // The window moves to a 240 Hz display and back; once each, and not while SDL has no answer.
    assert(!screen.Changed(0) && screen.Rate() == 59.997);
    assert(screen.Changed(240) && !screen.Changed(240) && Multiple(screen.Rate(), 60) == 4);
    assert(!screen.Changed(0) && !screen.Changed(240));
    assert(screen.Changed(59.997) && !screen.Changed(59.997) && Multiple(screen.Rate(), 60) == 1);
    // To one the vblank cannot keep step with.
    assert(screen.Changed(144) && Multiple(screen.Rate(), 60) == 0);
}

} // namespace

int main() {
    TestMultiple();
    TestScreen();
    TestRefresh();
    TestMove();
    std::puts("display sync ok");
    return 0;
}
