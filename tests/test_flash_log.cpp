// SPDX-License-Identifier: GPL-2.0-or-later
// The flash log (gpu/shim/resogun_flash_log.h): what it keeps, the zip F8 writes, and finding a picture
// that differs from the ones around it.
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <thread>

#include <miniz.h>

#include "../gpu/shim/resogun_flash_log.h"

using namespace ResogunFlashLog;

namespace {

int notices = 0;
void Notice(const char*, int) { ++notices; }

using Rgb = std::vector<u8>;
Rgb Plain(u8 level) { return Rgb(PictureBytes, level); }
// The ground: the lower half, darker by `by`.
Rgb Dark(u8 level, u8 by) {
    Rgb p = Plain(level);
    for (std::size_t i = PictureBytes / 2; i < PictureBytes; ++i) p[i] = u8(level - by);
    return p;
}

std::vector<u64> Hits(auto&& picture, u64 count) {
    Watch watch;
    std::vector<u64> hits;
    for (u64 n = 0; n < count; ++n) {
        if (const auto hit = watch.Feed(n, picture(n).data())) {
            hits.push_back(hit->picture);
            assert(hit->cells >= Watch::Least);
        }
    }
    return hits;
}

void TestWatch() {
    // One picture with a darker half is found, and only that one.
    assert(Hits([](u64 n) { return n == 60 ? Dark(120, 20) : Plain(120); }, 120) == std::vector<u64>{60});
    // A change that stays (a cut, a fade) is not one, nor is a whole scene getting slowly darker.
    assert(Hits([](u64 n) { return n >= 60 ? Dark(120, 40) : Plain(120); }, 120).empty());
    assert(Hits([](u64 n) { return Plain(u8(200 - n)); }, 120).empty());
    // Below what an eye could see.
    assert(Hits([](u64 n) { return n == 60 ? Dark(120, 4) : Plain(120); }, 120).empty());
    // Something that sways in every other picture is usual.
    assert(Hits([](u64 n) { return n % 2 ? Dark(120, 20) : Plain(120); }, 120).empty());
}

std::string Entry(mz_zip_archive& zip, const char* name) {
    std::size_t size = 0;
    void* data = mz_zip_reader_extract_file_to_heap(&zip, name, &size, 0);
    assert(data);
    std::string text(static_cast<char*>(data), size);
    mz_free(data);
    return text;
}

// The numbers of a file's pictures, which follow on from each other.
std::vector<u32> Numbers(const std::filesystem::path& path) {
    mz_zip_archive zip{};
    const std::string file = path.string();
    assert(mz_zip_reader_init_file(&zip, file.c_str(), 0));
    std::vector<u32> numbers;
    for (int part = 0; part < 10; ++part) {
        char name[32];
        std::snprintf(name, sizeof name, "events-%02d.bin", part);
        if (mz_zip_reader_locate_file(&zip, name, nullptr, 0) < 0) break;
        const std::string raw = Entry(zip, name);
        std::vector<Event> events(raw.size() / sizeof(Event));
        std::memcpy(events.data(), raw.data(), raw.size());
        for (const Event& e : events) {
            if (e.kind == Kind::Draw) numbers.push_back(e.count);
        }
    }
    mz_zip_reader_end(&zip);
    for (std::size_t i = 1; i < numbers.size(); ++i) assert(numbers[i] == numbers[i - 1] + 1);
    return numbers;
}

// Runs `count` pictures of three events each; the event's count names its picture.
void Run(Log& log, u64 count, u64 press_at = ~0ull) {
    for (u64 i = 0; i < count; ++i) {
        const u32 n = u32(log.Current());
        const u32 images[]{7u | Color << RoleShift, 9u};
        log.Add({.kind = Kind::Draw, .ps = 0x11, .vs = 0x22, .count = n}, images);
        log.Add({.kind = Kind::Dropped, .ps = 0x33, .count = n}, {}, "resources not bound");
        log.Add({.kind = Kind::Dispatch, .ps = 0x44, .count = n}, {}, "no pipeline");
        if (i == press_at) log.Press();
        if (const auto picture = log.EndPicture(1'700'000'000'000 + n * 100)) {
            log.Picture(*picture, Plain(u8(*picture)).data());
        }
    }
}

std::filesystem::path Wait(Log& log, const std::filesystem::path& last) {
    for (int i = 0; i < 2000 && (log.Writing() || log.Written() == last); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    assert(!log.Writing() && log.Written() != last);
    return log.Written();
}

void TestZip() {
    const auto folder = std::filesystem::path("out") / "flash-log-test";
    std::filesystem::remove_all(folder);
    Log& log = Get();
    assert(!On());
    log.Start(folder, "a test", Notice);
    assert(On());
    log.Image(Kind::ImageMade, 7, {.address = 0x1000, .width = 640, .height = 360, .layers = 1, .levels = 1, .format = 37});
    log.Image(Kind::ImageMade, 9, {.address = 0x2000, .width = 896, .height = 896, .layers = 5, .levels = 1, .format = 100});
    log.Image(Kind::ImageRemoved, 9, {.address = 0x2000});
    const float constants[4]{1, 2, 3, 4};
    // More pictures than are kept: the zip has the last ones, up to `After` past the key.
    Run(log, Kept + 100 + After + 1, Kept + 100);
    const auto path = Wait(log, {});
    assert(path.extension() == ".zip" && notices == 2);

    mz_zip_archive zip{};
    const std::string file = path.string();
    assert(mz_zip_reader_init_file(&zip, file.c_str(), 0));
    const std::string head = Entry(zip, "read-me.txt");
    assert(head.find("flash log 1\npictures 600\nsmall 120 68\nevent-bytes 48\nabout a test\n") == 0);
    std::istringstream pictures(Entry(zip, "pictures.txt"));
    std::string line, last;
    int lines = -1; // the heading
    while (std::getline(pictures, line)) ++lines, last = line;
    assert(lines == int(Kept));
    assert(last.starts_with("599 ") && last.ends_with(" 100 3 2 0 0 1"));

    // 10 parts of 60 pictures; every event is where its picture says.
    const u32 first = 100 + After + 1; // the first picture kept
    u32 n = first;
    for (int part = 0; part < 10; ++part) {
        char name[32];
        std::snprintf(name, sizeof name, "events-%02d.bin", part);
        const std::string raw = Entry(zip, name);
        assert(raw.size() == 60 * 3 * sizeof(Event));
        std::vector<Event> events(60 * 3);
        std::memcpy(events.data(), raw.data(), raw.size());
        for (int i = 0; i < 60; ++i, ++n) {
            const Event* e = &events[i * 3];
            assert(e[0].kind == Kind::Draw && e[0].count == n && e[0].images == 2 && e[0].reason == 0);
            assert(e[1].kind == Kind::Dropped && e[1].count == n && e[1].reason == 1);
            assert(e[2].kind == Kind::Dispatch && e[2].reason == 2);
        }
        std::snprintf(name, sizeof name, "small-%02d.bin", part);
        const std::string small = Entry(zip, name);
        assert(small.size() == 60 * PictureBytes);
        assert(u8(small[0]) == u8(first + part * 60) && small[PictureBytes] == 1 && small.back() == 1); // differences
        std::snprintf(name, sizeof name, "images-%02d.bin", part);
        assert(Entry(zip, name).size() == 60 * 2 * 4);
    }
    assert(Entry(zip, "reasons.txt") == "\nresources not bound\nno pipeline\n");
    // The image that went before the first picture kept is not in the table.
    const std::string table = Entry(zip, "image-table.txt");
    assert(table.find("\n7 1000 640 360 1 1 37 0 -\n") != std::string::npos && table.find("\n9 ") == std::string::npos);
    mz_zip_reader_end(&zip);

    // It runs on: a second press has the pictures from before the first one too, and a program's values.
    log.Values(0x55, 1, constants, sizeof constants);
    Run(log, After + 1, 0);
    const auto second = Wait(log, path);
    assert(Numbers(second).size() == Kept);
    zip = {};
    const std::string file2 = second.string();
    assert(mz_zip_reader_init_file(&zip, file2.c_str(), 0));
    const std::string values = Entry(zip, "values-09.bin");
    const u32 value_head[3]{0x55, 1, sizeof constants};
    assert(values.size() == sizeof value_head + sizeof constants && !std::memcmp(values.data(), value_head, sizeof value_head));
    mz_zip_reader_end(&zip);

    // Pictures that end while a file is written are left out, and the next file starts after them.
    Run(log, After + 1, 0);
    Run(log, 200);
    const auto third = Wait(log, second);
    Run(log, 20 + After + 1, 20);
    Numbers(third);
    assert(Numbers(Wait(log, third)).size() >= 20 + After + 1);
}

} // namespace

int main() {
    TestWatch();
    TestZip();
    std::puts("flash log ok");
    return 0;
}
