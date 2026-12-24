// SPDX-License-Identifier: GPL-2.0-or-later
// The flash log (settings.ini flash_log=1, off by default): how the last ten seconds of pictures were
// drawn, for faults that last a single picture. Every draw and dispatch with its programs, the images
// it drew into and read and a hash of the constants it was fed, every image made, loaded, copied or
// removed, every draw left out and why, and a small copy of each picture. All of it stays in memory;
// F8 writes it as one zip into the log folder, which tools/flash_log.py reads. It asks nothing of the
// GPU beyond the small copy, taken from the finished picture: a wait near the scene's own images could
// hide the fault it looks for. Off, a draw costs one relaxed load.
#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace ResogunFlashLog {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

inline constexpr u32 Width = 120, Height = 68;             ///< of the small copies
inline constexpr std::size_t PictureBytes = Width * Height * 3; ///< RGB, 8 bits each
inline constexpr u32 Kept = 600;                           ///< pictures: ten seconds at 60 a second
inline constexpr u32 After = 30;                           ///< pictures still taken after F8
inline constexpr u32 MostEvents = 20000;                   ///< of one picture; loading can bring more

/// What an Event is. tools/flash_log.py has the same list: add at the end, and raise Version for
/// any other change of what is written.
inline constexpr u32 Version = 1;
enum class Kind : u8 {
    Draw,            ///< handed to the GPU
    DrawIndirect,    ///< the same, with its counts in a buffer
    Dispatch,
    Special,         ///< a draw the renderer carries out itself: clear elimination, resolve, depth copy
    Dropped,         ///< a draw left out, `reason`
    DroppedDispatch, ///< a dispatch left out or carried out in another way, `reason`
    Late,            ///< a recorded draw left out as its pipeline was not built in time, or failed
    ImageMade,
    ImageRemoved,
    ImageLoaded,     ///< filled from the game's memory
    ImageCopied,     ///< from another image of the renderer
    ImageCleared,    ///< by the renderer, outside a pass
    ClearMade,       ///< a record "this surface is cleared" came (its image: the owner) ...
    ClearDropped,    ///< ... or went
};
enum Flag : u8 {
    DepthCleared = 1, ///< the pass began with cleared depth
    ColorCleared = 2, ///< ... or a cleared first color target
    Waited = 4,       ///< a barrier was recorded in front of it
    Feedback = 8,     ///< it read an image it drew into
    NotBuilt = 16,    ///< its pipeline was still being built when it was recorded
};
/// The role of an image in a draw: the top four bits of its entry, above the image's number.
enum Role : u32 { Read = 0, Color = 1, Depth = 2, Storage = 3 };
inline constexpr u32 RoleShift = 28;

/// One line of the log, written as it is. For images: `ps` is the image, `vs` the one copied from (for a
/// "cleared" record its address / 256), `count` x `instances` its size, `depth_control` its layers and
/// `mask` its flags.
struct Event {
    Kind kind{};
    u8 flags{};
    u8 reason{};     ///< index into reasons.txt
    u8 images{};     ///< entries of the image list that belong to it
    u16 width{}, height{}; ///< area drawn
    u32 ps{}, vs{};  ///< low halves of the programs' hashes; a dispatch has its program in ps
    u32 count{}, instances{}; ///< indices or vertices, or a dispatch's groups in x and y
    u32 ps_values{}, vs_values{}; ///< hash of the constants each program was fed
    u32 depth_control{}, mask{}, blend{}; ///< the guest's registers
    u32 mesh{};      ///< address of the indices, shortened
};
static_assert(sizeof(Event) == 48);

struct ImageFact {
    u64 address{};
    u32 width{}, height{}, layers{}, levels{}, format{};
    u64 made{}, removed{}; ///< picture numbers; removed 0: still there
};

/// Finds a picture that differs from the one before and the one after it where those two agree.
class Watch {
public:
    static constexpr u32 CellsX = Width / 2, CellsY = Height / 2, Cells = CellsX * CellsY;
    struct Hit { u64 picture{}; int cells{}, darker{}; };
    /// Takes the pictures in order. A hit comes 13 pictures late: what sways (leaves, water) changes
    /// some cells in every picture, so the pictures around it say how many are usual.
    std::optional<Hit> Feed(u64 picture, const u8* rgb);
    static constexpr int Least = 40; ///< cells beyond the usual, of 2040

private:
    struct Look { std::array<float, Cells * 3> mean; Hit hit; };
    static constexpr u32 Looks = 32;
    std::vector<Look> looks = std::vector<Look>(Looks);
    u64 fed{};
};

class Log {
public:
    /// Begins to record. `folder`: where F8 writes; `about`: a line on the program and the GPU for the
    /// zip; `notice`: shows the player a message (text, milliseconds), may be null.
    void Start(std::filesystem::path folder, std::string about, void (*notice)(const char*, int));

    /// Any thread. `images`: number | role << RoleShift, at most 255.
    void Add(Event event, std::span<const u32> images = {}, const char* reason = nullptr);
    void Image(Kind kind, u32 image, const ImageFact& fact, u32 flags = 0, u32 from = 0);
    /// The constants of the pass that lights the scene, as they were when it was recorded.
    void Values(u32 program, u32 slot, const void* data, u32 size);

    /// Ends a picture (`ms`: the time, milliseconds since 1970) and gives its number, for Picture().
    /// Nothing while F8's pictures are being written: recording begins anew after that.
    std::optional<u64> EndPicture(u64 ms);
    /// The small copy of a picture, some pictures later; in order, any one thread.
    void Picture(u64 picture, const u8* rgb);
    /// The number of the picture being made.
    u64 Current() const { return number.load(std::memory_order_relaxed); }

    /// F8: writes the pictures kept once `After` more are done.
    void Press() { pressed = true; }
    bool Writing() const { return writing; }
    /// The last zip written, empty when none was.
    std::filesystem::path Written();

private:
    struct Kept_ {
        std::vector<Event> events;
        std::vector<u32> images;
        std::vector<u8> values;
        std::array<u8, PictureBytes> rgb;
        u64 ms{}, left_out{};
        bool seen{}; ///< its small copy came
    };
    void Write(u64 from, u64 to);

    std::filesystem::path folder;
    std::string about;
    void (*notice)(const char*, int){};
    std::vector<Kept_> ring;
    std::mutex lock; ///< the picture being made, the image table and the reasons
    Kept_ now;
    std::unordered_map<u32, ImageFact> table;
    std::vector<const char*> reasons{""};
    std::filesystem::path written;
    Watch watch;
    std::atomic<u64> number{0}, landed{0};
    u64 first{0}, stop{0}, told{0};
    int tellings{0};
    std::atomic<bool> pressed{false}, writing{false};
};

inline std::atomic<bool> on{false}; ///< set by Log::Start
inline bool On() { return on.load(std::memory_order_relaxed); }
Log& Get();

} // namespace ResogunFlashLog
