// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// The game's draw lists that end in a flip: how many it handed over, and how many were read to their
// end, so that nothing drawn by them looks at the game's memory any more (videoout/video_out.cpp).
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>

class ResogunListsRead {
public:
    /// The game's thread, before the list goes to the GPU command thread.
    void Sent() {
        std::scoped_lock lock{mutex};
        ++sent;
    }

    /// At the flip that ends a list, in order after its draws and writes.
    void Read() {
        {
            std::scoped_lock lock{mutex};
            ++read;
        }
        done.notify_all();
    }

    /// Until every list handed over before this call is read; false when `limit` ran out first.
    bool Wait(std::chrono::milliseconds limit) {
        std::unique_lock lock{mutex};
        const std::uint64_t until = sent;
        return done.wait_for(lock, limit, [&] { return read >= until; });
    }

private:
    std::mutex mutex;
    std::condition_variable done;
    std::uint64_t sent = 0, read = 0;
};
