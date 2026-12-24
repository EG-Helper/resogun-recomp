// SPDX-License-Identifier: GPL-2.0-or-later
// resogun: the small copies of the flash log (resogun_flash_log.h).

#pragma once

#include <array>
#include <atomic>

#include "common/types.h"
#include "video_core/renderer_vulkan/vk_common.h"

#include <vk_mem_alloc.h>

namespace Vulkan {

class Instance;
class Scheduler;

class FlashPictures {
public:
    explicit FlashPictures(const Instance& instance) : instance{instance} {}
    ~FlashPictures();

    /// GPU command thread, per finished picture, in its command buffer and outside rendering: ends the
    /// picture in the flash log and copies `image` (General, just drawn) into it, once the GPU is done.
    void Record(Scheduler& scheduler, vk::Image image, u32 width, u32 height);

private:
    struct Slot {
        VkImage image{};
        VmaAllocation image_memory{};
        VkBuffer buffer{};
        VmaAllocation buffer_memory{};
        const u8* data{};
        std::atomic<bool> busy{}; ///< its copy has not been taken yet
    };
    bool Create();

    const Instance& instance;
    std::array<Slot, 4> slots; ///< the GPU is at most one picture behind (Presenter::PrepareFrame)
    u32 next{};
    enum class State { New, Ready, Failed } state{State::New};
};

} // namespace Vulkan
