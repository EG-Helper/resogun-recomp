// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <bit>
#include <bitset>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace Common {

/// resogun: calls `each(index)` for every set bit, lowest first, a 64-bit word at a time. Asking
/// a std::bitset bit by bit costs about 0.4 ns each, 650 ns a draw for the register blocks; its own
/// search (_Find_first) is in libstdc++ only, and the Windows build uses libc++.
template <std::size_t N, typename Each>
void ForEachSetBit(const std::bitset<N>& bits, Each&& each) {
    // All three libraries keep the bits in whole words from the lowest up.
    constexpr std::size_t Words = (N + 63) / 64;
    static_assert(sizeof(bits) == Words * sizeof(std::uint64_t));
    static_assert(std::is_trivially_copyable_v<std::bitset<N>>);
    static_assert(std::endian::native == std::endian::little);
    std::uint64_t words[Words];
    std::memcpy(words, &bits, sizeof(words));
    for (std::size_t word = 0; word < Words; ++word) {
        for (std::uint64_t left = words[word]; left; left &= left - 1) {
            each(word * 64 + static_cast<std::size_t>(std::countr_zero(left)));
        }
    }
}

} // namespace Common
