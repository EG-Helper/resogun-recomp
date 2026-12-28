// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <deque>
#include <functional>

#include "common/debug.h"
#include "common/polyfill_thread.h"
#include "core/libraries/videoout/video_out.h"
#include "resogun_display_sync.h"
#include "video_core/renderer_vulkan/vk_common.h"

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <queue>
#include <string>

namespace Vulkan {
struct Frame;
}

namespace Libraries::VideoOut {

struct VideoOutPort {
    SceVideoOutResolutionStatus resolution;
    std::array<VideoOutBuffer, MaxDisplayBuffers> buffer_slots;
    std::array<u64, MaxDisplayBuffers> buffer_labels; // should be contiguous in memory
    static_assert(sizeof(buffer_labels[0]) == 8u);
    std::array<BufferAttributeGroup, MaxDisplayBufferGroups> groups;
    FlipStatus flip_status;
    SceVideoOutVblankStatus vblank_status;
    std::vector<Kernel::OrbisKernelEqueue> flip_events;
    std::vector<Kernel::OrbisKernelEqueue> vblank_events;
    std::mutex vo_mutex;
    std::mutex port_mutex;
    std::condition_variable vo_cv;
    std::condition_variable vblank_cv;
    int flip_rate = 0;
    int prev_index = -1;
    bool is_open = false;
    bool is_hdr = false;

    s32 FindFreeGroup() const {
        s32 index = 0;
        while (index < groups.size() && groups[index].is_occupied) {
            index++;
        }
        return index;
    }

    bool IsVoLabel(const u64* address) const {
        const u64* start = &buffer_labels[0];
        const u64* end = &buffer_labels[MaxDisplayBuffers - 1];
        return address >= start && address <= end;
    }

    void WaitVoLabel(auto&& pred) {
        std::unique_lock lk{vo_mutex};
        vo_cv.wait(lk, pred);
    }

    void SignalVoLabel() {
        std::scoped_lock lk{vo_mutex};
        vo_cv.notify_one();
    }

    [[nodiscard]] int NumRegisteredBuffers() const {
        return std::count_if(buffer_slots.cbegin(), buffer_slots.cend(),
                             [](auto& buffer) { return buffer.group_index != -1; });
    }
};

struct ServiceThreadParams {
    u32 unknown;
    bool set_priority;
    u32 priority;
    bool set_affinity;
    u64 affinity;
};

class VideoOutDriver {
public:
    VideoOutDriver(u32 width, u32 height);
    ~VideoOutDriver();

    int Open(const ServiceThreadParams* params);
    void Close(s32 handle);

    VideoOutPort* GetPort(s32 handle);

    int RegisterBuffers(VideoOutPort* port, s32 startIndex, void* const* addresses, s32 bufferNum,
                        const BufferAttribute* attribute);
    int UnregisterBuffers(VideoOutPort* port, s32 attributeIndex);
    int ChangeBufferAttribute(VideoOutPort* port, s32 bufferIndex,
                              const BufferAttribute* attribute);

    /// resogun: press is runtime_press_submit's id of the button press this picture answers, or 0; tick_ns
    /// is LastTick when the game submitted it.
    bool SubmitFlip(VideoOutPort* port, s32 index, s64 flip_arg, bool is_eop = false,
                    u32 press = 0, s64 tick_ns = 0);
    /// resogun: steady-clock ns of the last vblank tick, which the picture submitted now follows.
    s64 LastTick() const {
        return tick_at.load(std::memory_order_relaxed);
    }
    /// resogun: the shot bar's pictures are shown as soon as they are drawn, as with Low latency, where a tick
    /// is a refresh of the display (src/runtime_game.c, golf_present).
    std::atomic<bool> at_shot_bar{false};
    /// resogun: pictures shown as soon as they were drawn, but too late for their refresh, since the start.
    std::atomic<u32> late_pictures{0};

private:
    struct Request {
        Vulkan::Frame* frame;
        VideoOutPort* port;
        s64 flip_arg;
        s32 index;
        bool eop;
        // resogun: steady-clock ns when the guest submitted the flip and when the GPU thread
        // queued it for the present thread (RESOGUN_FRAME_STATS flip latency).
        s64 submit_ns = 0;
        s64 queued_ns = 0;
        // resogun: already handed to the presenter when queued (RESOGUN_EARLY_PRESENT).
        bool presented = false;
        u32 press = 0; // resogun: runtime_press_submit's id, or 0

        operator bool() const noexcept {
            return frame != nullptr;
        }
    };

    void Flip(const Request& req);
    void DrawBlankFrame(); // Video port out not open
    void DrawLastFrame();  // Used when there is no flip request
    void SubmitFlipInternal(VideoOutPort* port, s32 index, s64 flip_arg, bool is_eop = false,
                            s64 submit_ns = 0, u32 press = 0, s64 tick_ns = 0);
    void PresentThread(std::stop_token token);
    void SteerThread(std::stop_token token);
    std::atomic<int> steer_refreshes{0}; ///< refreshes of the display a vblank to steer by, 0 for none
    std::atomic<s64> refresh_at{0}; ///< steady-clock ns of a refresh of the display, or 0
    std::atomic<bool> refreshes_steady{false}; ///< that display keeps its own rate: the vblank waits for it
    /// resogun: runs presenter work (acquire, blit, vkQueuePresent) off the vblank thread, in
    /// order. Acquire and present block while the GPU is the bottleneck (much longer on NVIDIA);
    /// on the vblank thread that delayed the guest's vblank events and its frame timing jumped.
    /// The presenter's frame pool still bounds how far the GPU command thread runs ahead.
    void SwapThread(std::stop_token token);
    void RunPresenter(std::function<void()> work, bool if_idle = false);
    void ShowFrame(Vulkan::Frame* frame, bool hdr, u32 press);
    /// resogun: whether pictures go to the display as soon as they are drawn (Low latency), not at the tick.
    bool ShowsAtOnce() const;
    /// resogun: waits until each picture shown at once is drawn, to count the ones too late for their refresh.
    void DrawnThread(std::stop_token token);
    struct Drawing {
        vk::Semaphore ready;
        u64 ready_tick;
        s64 tick_ns;
    };
    std::mutex drawing_mutex;
    std::condition_variable_any drawing_cv;
    std::deque<Drawing> drawing;
    std::atomic<s64> tick_at{0};
    std::atomic<bool> tick_is_refresh{false}; ///< the ticks are the display's own refreshes
    std::jthread drawn_thread;
    void PressShown(u32 press);
    void WatchPress();

    std::mutex swap_mutex;
    std::condition_variable_any swap_cv;
    std::deque<std::function<void()>> swap_queue;
    bool swap_busy = false;
    bool separate_swap = true;
    /// resogun: the present thread's own: a press whose picture went to the display but is not known to
    /// be on the screen yet, and one whose picture was not shown (window minimized).
    struct WatchedPress {
        std::string line;
        u64 id;           ///< Swapchain::LastPresent
        u64 presented_us; ///< runtime_press_now
        u32 waiting;      ///< pictures before it
    };
    std::optional<WatchedPress> watched_press;
    u32 unshown_press = 0;
    std::jthread swap_thread; ///< before present_thread: destroyed after it

    std::mutex mutex;
    VideoOutPort main_port{};
    std::jthread present_thread;
    std::queue<Request> requests;
};

} // namespace Libraries::VideoOut
