// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <semaphore>
#include <thread>
#include <utility>

namespace AmdGpu {

/// resogun: how many lists the game has handed over on each queue and how many of them are read, and
/// the hold of a thread of the game until those it handed over have landed in its memory.
class SentWork {
public:
    static constexpr std::size_t Queues = 64;
    enum class Held {
        Landed,      ///< all handed over before is drawn and in the game's memory
        ListsLate,   ///< the time was up before the lists were read
        LandingLate, ///< the lists were read in time, but not all has landed
        StillBehind, ///< not held: the GPU has not caught up since a hold that ran out
    };

    /// Under the lock of the queue, as the list goes into it.
    void Sent(std::size_t queue) {
        state->sent[queue].fetch_add(1, std::memory_order_relaxed);
    }
    /// Under the same lock, as it leaves.
    void Read(std::size_t queue) {
        state->read[queue].fetch_add(1, std::memory_order_release);
    }
    /// Nothing is open on any queue.
    void CaughtUp() {
        state->behind.store(false, std::memory_order_relaxed);
    }

    /// Until the lists handed over before this call are read and `land` has run on the thread that
    /// reads them; `command` hands it over there. Both together take `limit` at most. A `land` that
    /// has not begun by then never does.
    template <class Command, class Land>
    Held Hold(std::chrono::milliseconds limit, Command&& command, Land land) {
        const auto until = std::chrono::steady_clock::now() + limit;
        const std::shared_ptr<State> kept = state; // the program may end meanwhile and take this object away
        if (kept->behind.load(std::memory_order_relaxed)) {
            return Held::StillBehind;
        }
        std::array<std::uint64_t, Queues> wanted;
        for (std::size_t queue = 0; queue < Queues; ++queue) {
            wanted[queue] = kept->sent[queue].load(std::memory_order_relaxed);
        }
        for (std::size_t queue = 0; queue < Queues; ++queue) {
            while (kept->read[queue].load(std::memory_order_acquire) < wanted[queue]) {
                if (std::chrono::steady_clock::now() >= until) {
                    kept->behind.store(true, std::memory_order_relaxed);
                    return Held::ListsLate;
                }
                std::this_thread::sleep_for(std::chrono::microseconds{100});
            }
        }
        struct Landing {
            std::atomic<bool> given_up{false};
            std::binary_semaphore done{0};
        };
        const auto landing = std::make_shared<Landing>();
        command([landing, land = std::move(land)] {
            if (!landing->given_up.load(std::memory_order_relaxed)) {
                land();
            }
            landing->done.release();
        });
        if (landing->done.try_acquire_until(until)) {
            return Held::Landed;
        }
        landing->given_up.store(true, std::memory_order_relaxed);
        kept->behind.store(true, std::memory_order_relaxed);
        return Held::LandingLate;
    }

private:
    struct State {
        std::array<std::atomic<std::uint64_t>, Queues> sent{}, read{};
        std::atomic<bool> behind{false};
    };
    const std::shared_ptr<State> state = std::make_shared<State>();
};

} // namespace AmdGpu
