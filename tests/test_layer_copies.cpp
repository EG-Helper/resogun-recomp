// SPDX-License-Identifier: GPL-2.0-or-later
// Copies of several layers taken apart for AMD's driver (texture_cache/layer_copies.h). No game,
// Vulkan device or window required.
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <random>
#include <tuple>
#include <vector>
#include <boost/container/small_vector.hpp>

#include "video_core/texture_cache/layer_copies.h"

using Copies = boost::container::small_vector<vk::BufferImageCopy, 14>;

// Where each block of a picture comes from: level, layer, block column and row, place in the buffer.
using Block = std::tuple<u32, u32, u32, u32, u64>;

// Vulkan's rule for a copy of a block compressed format, written out block by block.
static void Add(const vk::BufferImageCopy& copy, u32 block_bytes, std::vector<Block>& blocks) {
    const u64 row = (copy.bufferRowLength ? copy.bufferRowLength : copy.imageExtent.width) + 3;
    const u64 rows = (copy.bufferImageHeight ? copy.bufferImageHeight : copy.imageExtent.height) + 3;
    for (u32 layer = 0; layer < copy.imageSubresource.layerCount; ++layer) {
        for (u32 y = 0; y * 4 < copy.imageExtent.height; ++y) {
            for (u32 x = 0; x * 4 < copy.imageExtent.width; ++x) {
                blocks.emplace_back(copy.imageSubresource.mipLevel,
                                    copy.imageSubresource.baseArrayLayer + layer, x, y,
                                    copy.bufferOffset +
                                        ((layer * (rows / 4) + y) * (row / 4) + x) * block_bytes);
            }
        }
    }
}

static std::vector<Block> All(const Copies& copies, u32 block_bytes) {
    std::vector<Block> blocks;
    for (const auto& copy : copies) Add(copy, block_bytes, blocks);
    std::ranges::sort(blocks);
    return blocks;
}

static vk::BufferImageCopy Level(u32 level, u64 offset, u32 pitch, u32 rows, u32 width, u32 height,
                                 u32 layers) {
    return {
        .bufferOffset = offset,
        .bufferRowLength = pitch,
        .bufferImageHeight = rows,
        .imageSubresource{.aspectMask = vk::ImageAspectFlagBits::eColor,
                          .mipLevel = level,
                          .baseArrayLayer = 0,
                          .layerCount = layers},
        .imageExtent = {width, height, 1},
    };
}

int main() {
    // The picture the fault was found in: 1500 x 1500, 4 layers, 8 bytes a block.
    {
        Copies copies;
        u64 offset = 0;
        for (u32 level = 0; level < 9; ++level) {
            const u32 size = std::max(1500u >> level, 1u);
            const u32 pitch = std::max((size + 31) / 32 * 32, 32u);
            copies.push_back(Level(level, offset, pitch, pitch, size, size, 4));
            offset += u64(pitch / 4) * (pitch / 4) * 8 * 4;
        }
        const Copies before = copies;
        const auto wanted = All(before, 8);
        // 1500 itself is whole blocks; 750, 375, 187, 93, 46, 23, 11 and 5 are not.
        assert(VideoCore::SplitPartBlockLayers(copies, 8) == 8);
        assert(copies.size() == 1 + 8 * 4);
        assert(copies[0] == before[0]);
        assert(All(copies, 8) == wanted);
    }
    // One layer, or whole blocks: nothing changes.
    {
        Copies copies{Level(4, 64, 96, 96, 93, 93, 1), Level(0, 0, 64, 64, 64, 64, 6)};
        const Copies before = copies;
        assert(VideoCore::SplitPartBlockLayers(copies, 16) == 0);
        assert(std::ranges::equal(copies, before));
    }
    // Any sizes: every block still comes from the same place, and none is left out or doubled.
    std::mt19937 random{1};
    const auto pick = [&](u32 low, u32 high) { return low + random() % (high - low + 1); };
    u32 split = 0, whole = 0;
    for (u32 round = 0; round < 20000; ++round) {
        const u32 block_bytes = pick(0, 1) ? 8 : 16;
        Copies copies;
        u32 expected = 0;
        for (u32 level = 0, levels = pick(1, 4); level < levels; ++level) {
            const u32 width = pick(1, 60), height = pick(1, 60), layers = pick(1, 7);
            const u32 pitch = pick(0, 3) ? (width + 3) / 4 * 4 + 4 * pick(0, 8) : 0;
            const u32 rows = pick(0, 3) ? (height + 3) / 4 * 4 + 4 * pick(0, 8) : 0;
            copies.push_back(Level(level, pick(0, 4096) * 16, pitch, rows, width, height, layers));
            expected += layers > 1 && (width % 4 || height % 4);
        }
        const auto wanted = All(copies, block_bytes);
        const u32 count = u32(copies.size());
        const u32 done = VideoCore::SplitPartBlockLayers(copies, block_bytes);
        assert(done == expected);
        assert(All(copies, block_bytes) == wanted);
        for (const auto& copy : copies) {
            assert(copy.imageSubresource.layerCount == 1 ||
                   (copy.imageExtent.width % 4 == 0 && copy.imageExtent.height % 4 == 0));
        }
        split += done;
        whole += count - done;
    }
    assert(split > 10000 && whole > 1000);
    std::printf("layer-copies-test: OK, %u copies taken apart, %u left whole\n", split, whole);
}
