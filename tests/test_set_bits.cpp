// SPDX-License-Identifier: GPL-2.0-or-later
// Common::ForEachSetBit finds what asking a std::bitset bit by bit finds, in the same order.
#include <cassert>
#include <random>
#include <vector>

#include "common/set_bits.h"

template <std::size_t N>
static void Same(const std::bitset<N>& bits) {
    std::vector<std::size_t> asked, found;
    for (std::size_t i = 0; i < N; ++i) {
        if (bits.test(i)) asked.push_back(i);
    }
    Common::ForEachSetBit(bits, [&](std::size_t i) { found.push_back(i); });
    assert(asked == found);
}

template <std::size_t N>
static void All() {
    std::bitset<N> bits;
    Same(bits);
    for (std::size_t i = 0; i < N; ++i) { // each bit alone, then with its neighbour
        bits.reset();
        bits.set(i);
        Same(bits);
        bits.set((i + 1) % N);
        Same(bits);
    }
    bits.set();
    Same(bits);
    std::mt19937 random{12345};
    for (int round = 0; round < 2000; ++round) {
        bits.reset();
        for (unsigned set = random() % 60; set; --set) bits.set(random() % N);
        Same(bits);
    }
}

int main() {
    All<0xD000 / 32>(); // the register blocks (AmdGpu::RegDirty)
    All<64>();
    All<100>();         // a last word that is not full
    // The set may be changed while it is walked: the walk goes by the set it began with.
    std::bitset<128> bits;
    bits.set(3).set(70);
    std::vector<std::size_t> found;
    Common::ForEachSetBit(bits, [&](std::size_t i) { bits.reset(); found.push_back(i); });
    assert((found == std::vector<std::size_t>{3, 70}));
}
