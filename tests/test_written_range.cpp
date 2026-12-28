// The bytes of an image that an eviction may write to the guest's memory (written_range.h), with a
// heap that takes the image's memory back in the way the game's does.
#include <cassert>
#include <cstdint>
#include <cstring>
#include <vector>
#include "video_core/texture_cache/written_range.h"

using VideoCore::ProtectedAllAlong;

namespace {
constexpr std::uint64_t Page = 4096;

/// Guest memory with one tracked image, and the texture cache's rules for a CPU write: one that
/// overlaps the image's bytes on a protected page marks it as changed and opens all its pages; one
/// beside them opens the first or the last page only.
struct Memory {
    std::vector<std::uint8_t> bytes = std::vector<std::uint8_t>(16 * Page);
    std::uint64_t begin, end, track_begin, track_end;
    std::uint32_t opened = 0;
    bool changed = false;

    Memory(std::uint64_t begin_, std::uint64_t size)
        : begin{begin_}, end{begin_ + size}, track_begin{begin_}, track_end{begin_ + size} {}

    bool Protected(std::uint64_t address) const {
        if (!track_begin) return false;
        const std::uint64_t page = address / Page;
        return page >= track_begin / Page && page <= (track_end - 1) / Page;
    }
    void Write(std::uint64_t address, std::uint64_t value) {
        if (Protected(address)) {
            if (address < end && begin < address + 8) {
                changed = true;
                track_begin = track_end = 0;
            } else if (address < begin) {
                opened |= 1;
                track_begin = (begin & ~(Page - 1)) + Page;
            } else {
                opened |= 2;
                track_end = (end - 1) & ~(Page - 1);
            }
        }
        std::memcpy(bytes.data() + address, &value, 8);
    }
    std::uint64_t Read(std::uint64_t address) const {
        std::uint64_t value;
        std::memcpy(&value, bytes.data() + address, 8);
        return value;
    }
    /// TrackImage: the image is bound again, all its pages are protected again.
    void Track() {
        track_begin = begin;
        track_end = end;
    }
    void Evict() {
        if (changed) return;
        const auto range = ProtectedAllAlong(begin, end, track_begin, track_end, opened);
        if (!range.Empty()) std::memset(bytes.data() + range.begin, 0xff, range.end - range.begin);
    }
};
} // namespace

int main() {
    // Nothing opened: all of it. Nothing protected: nothing.
    auto range = ProtectedAllAlong(0x1300, 0x5300, 0x1300, 0x5300, 0);
    assert(range.begin == 0x1300 && range.end == 0x5300);
    assert(ProtectedAllAlong(0x1300, 0x5300, 0, 0, 0).Empty());

    // The crash: a block's header 16 bytes before the image, then the free list's two links in the
    // image's first 16 bytes. The links stay; the image's other pages are written as before.
    {
        Memory memory(0x2300, 0x4000);
        memory.Write(0x22f8, 0x4011);
        assert(!memory.changed && !memory.Protected(0x2300));
        memory.Write(0x2300, 0x1078f58310);
        memory.Write(0x2308, 0x10788a0000);
        assert(!memory.changed); // nobody saw it
        memory.Evict();
        assert(memory.Read(0x2300) == 0x1078f58310 && memory.Read(0x2308) == 0x10788a0000);
        assert(memory.Read(0x2ff8) == 0 && memory.Read(0x3000) == ~std::uint64_t{0});
        assert(memory.Read(0x62f8) == ~std::uint64_t{0} && memory.Read(0x6300) == 0);
    }
    // The same when the image is bound once more in between: its pages are protected again, but
    // what the CPU wrote before that is still there.
    {
        Memory memory(0x2300, 0x4000);
        memory.Write(0x22f8, 0x4011);
        memory.Write(0x2300, 0x1078f58310);
        memory.Track();
        memory.Evict();
        assert(memory.Read(0x2300) == 0x1078f58310);
    }
    // The last page: the size at a free block's end, and then the next block's data before it.
    {
        Memory memory(0x2300, 0x4000);
        memory.Write(0x6300, 0x4010);
        memory.Write(0x62f0, 42);
        memory.Evict();
        assert(memory.Read(0x62f0) == 42 && memory.Read(0x6000) == 0);
        assert(memory.Read(0x5ff8) == ~std::uint64_t{0});
        assert(memory.Read(0x2300) == ~std::uint64_t{0});
    }
    // An image on two pages, both opened: nothing is left to write.
    assert(ProtectedAllAlong(0x1300, 0x2300, 0x2000, 0x2000, 3).Empty());
    // One page, and an end on a page's border.
    assert(ProtectedAllAlong(0x1300, 0x1400, 0x1300, 0x1400, 1).Empty());
    range = ProtectedAllAlong(0x1000, 0x5000, 0x1000, 0x5000, 0);
    assert(range.begin == 0x1000 && range.end == 0x5000);
    // A write inside the image, on a page that was never opened, is seen: not written at all.
    {
        Memory memory(0x2300, 0x4000);
        memory.Write(0x3010, 7);
        memory.Evict();
        assert(memory.changed && memory.Read(0x3010) == 7 && memory.Read(0x3018) == 0);
    }
}
