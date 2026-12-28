// SPDX-License-Identifier: GPL-2.0-or-later
// Keeping step with the display (gpu/shim/resogun_display_sync.h): waiting for one with a steady rate,
// steering the timer until that is known, and leaving it alone on one without.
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

void TestSteady() {
    Steady steady;
    for (int i = 0; i < 7; ++i) assert(!steady.Look(true));
    assert(steady.Look(true));
    // One look that a busy PC spoiled changes nothing, two in a row do.
    assert(steady.Look(false) && steady.Look(true) && steady.Look(false) && !steady.Look(false));
    for (int i = 0; i < 7; ++i) assert(!steady.Look(true));
    assert(steady.Look(true));
}

// Vblanks waited for on a display with `refreshes` of them each, a wait waking up to `late` after a refresh,
// and `work` between them: how far after a refresh they come, and how long the longest is.
void Wait(int refreshes, ns late, ns work) {
    const ns period = 16666668ns, refresh = period / refreshes; // a whole number of ns for 2, 3 and 4
    Clock::time_point now{1h};
    unsigned random = 1;
    const auto clock = [&] { return now; };
    const auto wait = [&] {
        random = random * 1103515245u + 12345u;
        now += refresh - (now - Clock::time_point{1h}) % refresh + late * int((random >> 16) % 1000) / 1000;
        return true;
    };
    // The first one from the timer, a quarter of a refresh after one.
    Clock::time_point last = now += refresh / 4;
    const auto first = last;
    ns most = 0ns, longest = 0ns, shortest = 1h;
    for (int i = 0; i < 36000; ++i) {
        now += work;
        assert(WaitTick(last, period, refreshes, wait, clock));
        most = std::max(most, ns{(now - Clock::time_point{1h}) % refresh});
        longest = std::max(longest, ns{now - last});
        if (i) shortest = std::min(shortest, ns{now - last});
        last = now;
    }
    assert(most <= late && longest <= period + late && shortest >= period - late);
    const ns off = (last - first) - 36000 * period;
    assert(off <= late && off >= -refresh / 4);
}

void TestWait() {
    for (const int refreshes : {1, 2, 3, 4}) {
        for (const ns late : {1ns, 100000ns, 500000ns}) {
            for (const ns work : {0ns, 1000000ns, 11000000ns}) Wait(refreshes, late, work);
        }
    }
    // Nothing to wait for: the call fails, or returns at once.
    const Clock::time_point t{1h};
    assert(!WaitTick(t, 16667us, 2, [] { return false; }, [&] { return t + 20ms; }));
    assert(!WaitTick(t, 16667us, 2, [] { return true; }, [&] { return t + 1us; }));
}

void TestSlowed() {
    const ns period = 16666667ns;
    const auto run = [&](ns step, int ticks) {
        Slowed slowed;
        Clock::time_point at{1h};
        for (int i = 0; i < ticks; ++i, at += step) {
            if (slowed.Tick(at, period)) return i;
        }
        return -1;
    };
    // The display's own rate (59.94 too), for ten minutes; then one that follows our pictures.
    assert(run(period, 36000) < 0 && run(16683333ns, 36000) < 0);
    assert(run(17200us, 36000) == 480 && run(21ms, 36000) == 480);
    // A pause now and then is not it, nor is one long one.
    Slowed slowed;
    Clock::time_point at{1h};
    for (int i = 0; i < 36000; ++i, at += period) {
        if (i % 60 == 0) at += period / 2;
        if (i == 5000) at += 3s;
        assert(!slowed.Tick(at, period));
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
    TestSteady();
    TestWait();
    TestSlowed();
    std::puts("display sync ok");
    return 0;
}
