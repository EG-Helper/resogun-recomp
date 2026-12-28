#pragma once

#include <algorithm>
#include <cstdint>

namespace VideoCore {

/// resogun: an image's bytes that an eviction may still write to the guest's memory.
struct WrittenRange {
    std::uint64_t begin, end;
    bool Empty() const { return begin >= end; }
};

/// The first and last page of an image can hold other data beside it. A CPU write to that data
/// opens the page without marking the image as changed, and from then on nobody sees the CPU write
/// to the image's own bytes there. A heap does that when the game frees an image: first the block's
/// header, just before the image, then the free list's links in the image's first 16 bytes. Writing
/// the whole image back put pixels over those links, and the next free beside it crashed the game
/// (v0.1.15-rc3, an 8 GB card at 1080p past the pressure mark). So only pages that never stopped being
/// protected are written: a CPU write to those marks the image as changed, and it is not written.
/// `opened`: bit 0 the first page, bit 1 the last was opened at any time (Image::opened_edges).
/// `track_begin`, `track_end`: what is protected now, 0 when nothing is.
inline WrittenRange ProtectedAllAlong(std::uint64_t image_begin, std::uint64_t image_end,
                                      std::uint64_t track_begin, std::uint64_t track_end,
                                      std::uint32_t opened) {
    constexpr std::uint64_t Page = 4096;
    if (!track_begin || !track_end) {
        return {image_begin, image_begin};
    }
    std::uint64_t begin = std::max(image_begin, track_begin);
    std::uint64_t end = std::min(image_end, track_end);
    if (opened & 1) {
        begin = std::max(begin, (image_begin & ~(Page - 1)) + Page);
    }
    if (opened & 2) {
        end = std::min(end, (image_end - 1) & ~(Page - 1));
    }
    return {begin, std::max(begin, end)};
}

} // namespace VideoCore
