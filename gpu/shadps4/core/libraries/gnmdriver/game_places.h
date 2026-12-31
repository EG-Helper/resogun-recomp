// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>

/// resogun: the body of a naked function without arguments that the game calls: goes on in
/// `function(entry, frame)`, `entry` where the return address stands, `frame` the caller's frame
/// pointer. Later it is hard to find: on Windows our own frames do not begin where it is saved.
#define GO_ON_WITH_CALLER(function)                                                                \
    __asm__("movq %%rsp, %%rdi\n\tmovq %%rbp, %%rsi\n\tjmp %P0" : : "i"(&function))

namespace Libraries::GnmDriver {

/// resogun: the places in the game that led to such a call, innermost first, as offsets in its
/// program, whose code keeps the frame pointer; "unknown" if it did not come from there. Reads
/// nothing at or behind `stack_end`, so a chain that is broken only ends early.
inline std::string PlacesInGame(const std::uint64_t* entry, const std::uint64_t* frame,
                                const std::uint64_t* stack_end,
                                std::uint64_t program = 0x800000000) {
    constexpr std::uint64_t Size = 0x2000000;
    const auto number = [](const std::uint64_t* at) { return reinterpret_cast<std::uint64_t>(at); };
    std::string places;
    std::uint64_t back = *entry;
    const std::uint64_t* last = entry;
    for (int i = 0; i < 5 && back - program < Size; ++i) {
        char place[24];
        std::snprintf(place, sizeof place, "%s0x%llx", i ? " " : "",
                      static_cast<unsigned long long>(back - program));
        places += place;
        if (number(frame) % 8 || frame <= last || frame >= stack_end ||
            number(stack_end) - number(frame) < 16) {
            break;
        }
        last = frame;
        back = frame[1];
        frame = reinterpret_cast<const std::uint64_t*>(frame[0]);
    }
    return places.empty() ? "unknown" : places;
}

} // namespace Libraries::GnmDriver
