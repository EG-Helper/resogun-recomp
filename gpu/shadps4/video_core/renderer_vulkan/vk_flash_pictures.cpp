// SPDX-License-Identifier: GPL-2.0-or-later
#include "video_core/renderer_vulkan/vk_flash_pictures.h"

#include <chrono>
#include <cstdio>

#include "resogun_flash_log.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"

namespace Vulkan {

namespace FlashLog = ResogunFlashLog;

FlashPictures::~FlashPictures() {
    for (auto& slot : slots) {
        if (slot.image) vmaDestroyImage(instance.GetAllocator(), slot.image, slot.image_memory);
        if (slot.buffer) vmaDestroyBuffer(instance.GetAllocator(), slot.buffer, slot.buffer_memory);
    }
}

bool FlashPictures::Create() {
    const VkImageCreateInfo image_ci = vk::ImageCreateInfo{
        .imageType = vk::ImageType::e2D,
        .format = vk::Format::eR8G8B8A8Unorm,
        .extent = {FlashLog::Width, FlashLog::Height, 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = vk::SampleCountFlagBits::e1,
        .usage = vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eTransferSrc,
    };
    const VkBufferCreateInfo buffer_ci{.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                                       .size = FlashLog::Width * FlashLog::Height * 4,
                                       .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    const VmaAllocationCreateInfo image_alloc{.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    const VmaAllocationCreateInfo buffer_alloc{
        .flags = VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT,
        .usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST};
    for (auto& slot : slots) {
        VmaAllocationInfo info{};
        if (vmaCreateImage(instance.GetAllocator(), &image_ci, &image_alloc, &slot.image, &slot.image_memory,
                           nullptr) != VK_SUCCESS ||
            vmaCreateBuffer(instance.GetAllocator(), &buffer_ci, &buffer_alloc, &slot.buffer, &slot.buffer_memory,
                            &info) != VK_SUCCESS) {
            return false;
        }
        slot.data = static_cast<const u8*>(info.pMappedData);
    }
    return true;
}

void FlashPictures::Record(Scheduler& scheduler, vk::Image image, u32 width, u32 height) {
    const u64 ms = u64(std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::system_clock::now().time_since_epoch())
                           .count());
    const auto picture = FlashLog::Get().EndPicture(ms);
    if (state == State::New) {
        state = Create() ? State::Ready : State::Failed;
        if (state == State::Failed) std::printf("Flash log: no memory for its small pictures\n");
    }
    Slot& slot = slots[next];
    if (!picture || state == State::Failed || slot.busy) {
        return;
    }
    next = (next + 1) % slots.size();
    slot.busy = true;

    const auto cmdbuf = scheduler.CommandBuffer();
    constexpr vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
    constexpr vk::ImageSubresourceLayers layer{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
    using Stage = vk::PipelineStageFlagBits2;
    using Access = vk::AccessFlagBits2;
    // Only what the copy needs: the pass that drew this picture, then the copy itself. A wider wait
    // here would also hold back the next picture's passes, and with them a fault between the two.
    const std::array before{
        vk::ImageMemoryBarrier2{.srcStageMask = Stage::eColorAttachmentOutput,
                                .srcAccessMask = Access::eColorAttachmentWrite,
                                .dstStageMask = Stage::eBlit,
                                .dstAccessMask = Access::eTransferRead,
                                .oldLayout = vk::ImageLayout::eGeneral,
                                .newLayout = vk::ImageLayout::eGeneral,
                                .image = image,
                                .subresourceRange = range},
        vk::ImageMemoryBarrier2{.srcStageMask = Stage::eCopy,
                                .srcAccessMask = Access::eNone,
                                .dstStageMask = Stage::eBlit,
                                .dstAccessMask = Access::eTransferWrite,
                                .oldLayout = vk::ImageLayout::eUndefined,
                                .newLayout = vk::ImageLayout::eTransferDstOptimal,
                                .image = slot.image,
                                .subresourceRange = range},
    };
    cmdbuf.pipelineBarrier2({.imageMemoryBarrierCount = u32(before.size()), .pImageMemoryBarriers = before.data()});
    const vk::ImageBlit blit{
        .srcSubresource = layer,
        .srcOffsets = std::array{vk::Offset3D{0, 0, 0}, vk::Offset3D{s32(width), s32(height), 1}},
        .dstSubresource = layer,
        .dstOffsets = std::array{vk::Offset3D{0, 0, 0}, vk::Offset3D{s32(FlashLog::Width), s32(FlashLog::Height), 1}},
    };
    cmdbuf.blitImage(image, vk::ImageLayout::eGeneral, slot.image, vk::ImageLayout::eTransferDstOptimal, blit,
                     vk::Filter::eLinear);
    const vk::ImageMemoryBarrier2 between{.srcStageMask = Stage::eBlit,
                                          .srcAccessMask = Access::eTransferWrite,
                                          .dstStageMask = Stage::eCopy,
                                          .dstAccessMask = Access::eTransferRead,
                                          .oldLayout = vk::ImageLayout::eTransferDstOptimal,
                                          .newLayout = vk::ImageLayout::eTransferSrcOptimal,
                                          .image = slot.image,
                                          .subresourceRange = range};
    cmdbuf.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &between});
    cmdbuf.copyImageToBuffer(slot.image, vk::ImageLayout::eTransferSrcOptimal, slot.buffer,
                             vk::BufferImageCopy{.imageSubresource = layer,
                                                 .imageExtent = {FlashLog::Width, FlashLog::Height, 1}});
    const vk::BufferMemoryBarrier2 after{.srcStageMask = Stage::eCopy,
                                         .srcAccessMask = Access::eTransferWrite,
                                         .dstStageMask = Stage::eHost,
                                         .dstAccessMask = Access::eHostRead,
                                         .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                         .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                         .buffer = slot.buffer,
                                         .size = VK_WHOLE_SIZE};
    cmdbuf.pipelineBarrier2({.bufferMemoryBarrierCount = 1, .pBufferMemoryBarriers = &after});
    scheduler.DeferPriorityOperation([&slot, picture = *picture, allocator = instance.GetAllocator()] {
        vmaInvalidateAllocation(allocator, slot.buffer_memory, 0, VK_WHOLE_SIZE);
        std::array<u8, FlashLog::PictureBytes> rgb;
        for (size_t i = 0; i < rgb.size() / 3; ++i) {
            for (size_t c = 0; c < 3; ++c) rgb[i * 3 + c] = slot.data[i * 4 + c];
        }
        slot.busy = false;
        FlashLog::Get().Picture(picture, rgb.data());
    });
}

} // namespace Vulkan
