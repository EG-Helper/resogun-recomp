// SPDX-License-Identifier: GPL-2.0-or-later
// resogun: loading the small levels of block compressed pictures with several layers on AMD.
#pragma once

#include <utility>

#include "common/types.h"
#include "video_core/renderer_vulkan/vk_common.h"

namespace VideoCore {

/// A copy of several layers whose extent ends inside a 4x4 block becomes one copy per layer.
/// AMD's Windows driver loads only the whole blocks of such a copy when it carries more than one
/// layer: the right and lower edge of a small level kept what lay in that memory before. The
/// bytes read and the texels written stay the same. Only for block compressed formats;
/// `block_bytes` is the size of one block. Returns how many copies were taken apart.
template <typename Copies>
u32 SplitPartBlockLayers(Copies& copies, u32 block_bytes) {
    constexpr u32 Block = 4;
    const auto in_blocks = [](u32 texels) { return u64(texels + Block - 1) / Block; };
    u32 split = 0;
    Copies out;
    for (const vk::BufferImageCopy& copy : copies) {
        const u32 layers = copy.imageSubresource.layerCount;
        const auto& extent = copy.imageExtent;
        if (layers < 2 || (extent.width % Block == 0 && extent.height % Block == 0)) {
            out.push_back(copy);
            continue;
        }
        ++split;
        // Vulkan's own distance from one layer to the next in the buffer.
        const u64 layer_bytes =
            in_blocks(copy.bufferRowLength ? copy.bufferRowLength : extent.width) *
            in_blocks(copy.bufferImageHeight ? copy.bufferImageHeight : extent.height) *
            block_bytes;
        for (u32 layer = 0; layer < layers; ++layer) {
            vk::BufferImageCopy one = copy;
            one.bufferOffset += layer * layer_bytes;
            one.imageSubresource.baseArrayLayer += layer;
            one.imageSubresource.layerCount = 1;
            out.push_back(one);
        }
    }
    if (split) {
        copies = std::move(out);
    }
    return split;
}

} // namespace VideoCore
