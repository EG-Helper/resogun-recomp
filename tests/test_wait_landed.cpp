// A map of the game takes longer to draw than the game waits for it. The game gives up, takes the map's memory for a
// block of its heap and writes the block's head there. Does the head survive the landing of the map?
// The queue of pictures on their way and the hold (SentWork) are the real ones, the rest is played here.
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>
#include "core/libraries/gnmdriver/game_places.h"
#include "video_core/amdgpu/sent_work.h"
#include "video_core/texture_cache/readback_queue.h"

using namespace std::chrono_literals;
using Libraries::GnmDriver::PlacesInGame;

extern "C" {
__attribute__((sysv_abi)) int outer();
__attribute__((sysv_abi)) int asked();
extern const char outer_back[], inner_back[];
int (*slot)() __attribute__((sysv_abi));
}
__asm__(".text\n"
        "outer: pushq %rbp\n movq %rsp, %rbp\n subq $32, %rsp\n call inner\n"
        "outer_back: movq %rbp, %rsp\n popq %rbp\n ret\n"
        "inner: pushq %rbp\n movq %rsp, %rbp\n pushq %r14\n pushq %rbx\n call jump\n"
        "inner_back: popq %rbx\n popq %r14\n popq %rbp\n ret\n"
        "jump: jmpq *slot(%rip)\n"
        ".globl outer, outer_back, inner_back\n");

namespace {
constexpr std::uint64_t Map = 0x10000, Size = 0x8000, Head = 0x4dd8; // the head lies on a page in the middle of the map
constexpr std::uint8_t Class = 0x30;
using Held = AmdGpu::SentWork::Held;

struct Card {
    std::mutex mutex;
    std::vector<std::uint8_t> memory = std::vector<std::uint8_t>(Size, 0);
    VideoCore::ReadbackQueue<std::vector<std::uint8_t>> on_the_way;
    AmdGpu::SentWork work;
    std::atomic<bool> mark{false}, over{false};
    std::function<void()> command; // under the mutex

    void Land() {
        std::scoped_lock lock{mutex};
        on_the_way.Retire([](auto) { return true; }, [&](auto& entry) { std::memcpy(memory.data(), entry.payload.data(), entry.size); });
    }
    /// The thread that reads the lists: the drawing takes its time, then the copy is asked for, then the mark is written.
    void RunList(std::chrono::milliseconds drawing) {
        std::this_thread::sleep_for(drawing);
        {
            std::scoped_lock lock{mutex};
            on_the_way.Push(Map, Size, 1, std::vector<std::uint8_t>(Size, Class));
        }
        mark = true;
        work.Read(0);
        std::this_thread::sleep_for(20ms); // the card
        do { // it goes on taking commands
            std::function<void()> now;
            {
                std::scoped_lock lock{mutex};
                now.swap(command);
            }
            now ? now() : Land();
            std::this_thread::sleep_for(1ms);
        } while (!over);
    }
    /// A write of the game: it waits for a copy on its way to that page.
    void Write(std::uint64_t at, std::uint64_t value) {
        for (;; std::this_thread::sleep_for(1ms)) {
            std::scoped_lock lock{mutex};
            if (!on_the_way.RequiredTick(Map + at, sizeof value)) {
                std::memcpy(memory.data() + at, &value, sizeof value);
                return;
            }
        }
    }
};

bool HeadSurvives(std::chrono::milliseconds drawing, bool held) {
    constexpr std::uint64_t Written = 0x2058585878;
    Card card;
    card.work.Sent(0);
    std::thread reader{[&] { card.RunList(drawing); }};
    const auto until = std::chrono::steady_clock::now() + 30ms; // the game's second
    while (!card.mark && std::chrono::steady_clock::now() < until) {
        std::this_thread::sleep_for(100us);
    }
    if (!card.mark && held) {
        const auto hand = [&](auto command) {
            std::scoped_lock lock{card.mutex};
            card.command = std::move(command);
        };
        assert(card.work.Hold(10s, hand, [&] { card.Land(); }) == Held::Landed);
        assert(card.mark && !card.on_the_way.Bytes());
    }
    card.Write(Head, Written);
    card.over = true;
    reader.join();
    std::uint64_t now = 0;
    std::memcpy(&now, card.memory.data() + Head, sizeof now);
    assert(now == Written || now == 0x3030303030303030); // the block's own, or eight cells of the map
    return now == Written;
}

/// The limit holds for both halves, and no second hold comes before the card has caught up.
void Limits() {
    static int landed = 0;
    AmdGpu::SentWork work;
    std::function<void()> command;
    const auto keep = [&](auto one) { command = std::move(one); };
    const auto land = [] { ++landed; };
    const auto took = [](auto&& call) {
        const auto begin = std::chrono::steady_clock::now();
        call();
        return std::chrono::steady_clock::now() - begin;
    };

    // The lists never come through.
    work.Sent(3);
    assert(took([&] { assert(work.Hold(50ms, keep, land) == Held::ListsLate); }) < 1s);
    assert(!command);
    assert(took([&] { assert(work.Hold(10s, keep, land) == Held::StillBehind); }) < 1s);
    work.Read(3); // that one is through, but not all has been at any moment
    assert(work.Hold(10s, keep, land) == Held::StillBehind);
    work.CaughtUp();

    // They come through, the turn of the landing comes too late: then it does nothing any more.
    assert(took([&] { assert(work.Hold(50ms, keep, land) == Held::LandingLate); }) < 1s);
    assert(command && landed == 0);
    assert(work.Hold(10s, keep, land) == Held::StillBehind);
    std::thread late{std::move(command)};
    late.join();
    assert(landed == 0);
    work.CaughtUp();

    // The landing has begun and takes longer than the caller waits: it ends when the caller has long gone on.
    std::thread slow;
    const auto begin = [&](auto one) { slow = std::thread{std::move(one)}; };
    assert(took([&] { assert(work.Hold(50ms, begin, [] { std::this_thread::sleep_for(300ms); ++landed; }) == Held::LandingLate); }) < 250ms);
    slow.join();
    assert(landed == 1);
    work.CaughtUp();

    // The program ends during a hold and takes the counts away.
    auto going = std::make_unique<AmdGpu::SentWork>();
    going->Sent(0);
    std::thread held{[&] { assert(going->Hold(200ms, keep, land) == Held::ListsLate); }};
    std::this_thread::sleep_for(50ms);
    going.reset();
    held.join();

    // Lists that are handed over during the hold do not make it longer, on any queue.
    work.Sent(0);
    std::atomic<bool> stop{false};
    std::thread other{[&] {
        work.Read(0);
        for (int i = 0; !stop; ++i) {
            work.Sent(i % 2);
            std::this_thread::sleep_for(100us);
        }
    }};
    assert(work.Hold(10s, [](auto one) { one(); }, land) == Held::Landed);
    assert(landed == 2);
    stop = true;
    other.join();
}
/// The line in the log names places in the game. A chain of frames that is broken must not lead out of the stack: the stack
/// here is exactly as large as it says, so that the address checker sees each step beside it.
void Places() {
    constexpr std::uint64_t Program = 0x800000000;
    const auto stack = std::make_unique<std::uint64_t[]>(16);
    const auto* const end = &stack[16];
    const auto at = [&](std::uint64_t i) { return reinterpret_cast<std::uint64_t>(stack.get()) + i * 8; };
    const auto frame = [&](int i, std::uint64_t next, std::uint64_t back) { stack[i] = next, stack[i + 1] = back; };
    const auto places = [&](const std::uint64_t* stack_end) { return PlacesInGame(&stack[0], &stack[4], stack_end); };
    stack[0] = Program + 0xfbc37a;
    frame(4, at(10), Program + 0xdd2e22);
    frame(10, 0, Program + 0xdd0100);
    assert(places(end) == "0xfbc37a 0xdd2e22 0xdd0100");
    assert(places(nullptr) == "0xfbc37a");   // the end is not known
    assert(places(&stack[0]) == "0xfbc37a"); // it runs on another stack
    for (const std::uint64_t broken : {at(15), at(16), at(17), at(12) + 1, at(0), at(0) - 8, ~std::uint64_t{7}, std::uint64_t{0}, std::uint64_t{0x41}}) {
        frame(10, broken, Program + 0xdd0100);
        assert(places(end) == "0xfbc37a 0xdd2e22 0xdd0100");
        assert(PlacesInGame(&stack[0], reinterpret_cast<const std::uint64_t*>(broken), end) == "0xfbc37a");
    }
    frame(10, at(14), Program + 0xdd0100); // the last place that fits
    frame(14, at(16), Program + 0xd13750);
    assert(places(end) == "0xfbc37a 0xdd2e22 0xdd0100 0xd13750");
    frame(4, at(10), 0x7ff700001234); // one of ours in between
    assert(places(end) == "0xfbc37a");
    stack[0] = 0x7ff700001234;
    assert(places(end) == "unknown");
}

/// The same through a real call, as the game makes it: from code that keeps the frame pointer, by a jump through a slot.
std::string found;
__attribute__((sysv_abi)) int Asked(const std::uint64_t* entry, const std::uint64_t* frame) {
    found = PlacesInGame(entry, frame, entry + 11, reinterpret_cast<std::uint64_t>(&outer)); // up to the end of outer's frame
    return 7;
}
void PlacesOfACall() {
    slot = &asked;
    assert(outer() == 7);
    char wanted[64];
    std::snprintf(wanted, sizeof wanted, "0x%llx 0x%llx", static_cast<unsigned long long>(inner_back - reinterpret_cast<const char*>(&outer)),
                  static_cast<unsigned long long>(outer_back - reinterpret_cast<const char*>(&outer)));
    std::printf("places of a call: %s, wanted %s\n", found.c_str(), wanted);
    assert(found.starts_with(wanted));
}
} // namespace

__attribute__((naked, sysv_abi)) int asked() {
    GO_ON_WITH_CALLER(Asked);
}

int main() {
    assert(HeadSurvives(0ms, false));    // the mark comes in time: the guarded page makes the game wait
    assert(!HeadSurvives(150ms, false)); // the fault: the mark comes too late, the map lands on the head
    assert(HeadSurvives(150ms, true));
    assert(HeadSurvives(0ms, true));
    Limits();
    Places();
    PlacesOfACall();
    std::puts("wait landed: ok");
}
