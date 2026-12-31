// SPDX-License-Identifier: GPL-2.0-or-later
// Waiting for the game's draw lists to be read (gpu/shim/resogun_lists_read.h).
#include <atomic>
#include <cassert>
#include <cstdio>
#include <thread>

#include "../gpu/shim/resogun_lists_read.h"

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

int main() {
    ResogunListsRead lists;
    // Nothing handed over, or all of it read: no wait.
    auto start = Clock::now();
    assert(lists.Wait(5s));
    lists.Sent();
    lists.Read();
    assert(lists.Wait(5s) && Clock::now() - start < 1s);
    // Never read: the limit ends the wait, and the list still counts later.
    lists.Sent();
    start = Clock::now();
    assert(!lists.Wait(30ms) && Clock::now() - start >= 29ms);
    // Read by another thread: the wait ends with it, not before the list from earlier either.
    lists.Sent();
    std::atomic<int> read{0};
    std::thread reader([&] {
        for (int i = 0; i < 2; ++i) {
            std::this_thread::sleep_for(20ms);
            ++read;
            lists.Read();
        }
    });
    assert(lists.Wait(5s) && read == 2);
    reader.join();
    // Lists handed over during the wait are not waited for.
    lists.Sent();
    std::thread game([&] {
        std::this_thread::sleep_for(20ms);
        lists.Sent();
        lists.Read();
    });
    assert(lists.Wait(5s));
    game.join();
    assert(!lists.Wait(1ms));
    lists.Read();
    assert(lists.Wait(5s));
    std::puts("lists-read-test: ok");
}
