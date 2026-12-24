// SPDX-License-Identifier: GPL-2.0-or-later
#include "resogun_flash_log.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <thread>

#include <miniz.h>

namespace ResogunFlashLog {

namespace {

std::string Clock(u64 ms, const char* format) {
    const std::time_t t = std::time_t(ms / 1000);
    char text[32]{};
    std::strftime(text, sizeof text, format, std::localtime(&t));
    return text;
}

template <typename T>
void Append(std::vector<u8>& out, const std::vector<T>& in) {
    const auto* bytes = reinterpret_cast<const u8*>(in.data());
    out.insert(out.end(), bytes, bytes + in.size() * sizeof(T));
}

} // namespace

std::optional<Watch::Hit> Watch::Feed(u64 picture, const u8* rgb) {
    Look& next = looks[fed % Looks];
    next.mean.fill(0);
    for (u32 y = 0; y < CellsY * 2; ++y) {
        for (u32 x = 0; x < CellsX * 2; ++x) {
            for (u32 c = 0; c < 3; ++c) {
                next.mean[(y / 2 * CellsX + x / 2) * 3 + c] += rgb[(y * Width + x) * 3 + c] / 4.f;
            }
        }
    }
    next.hit = {.picture = picture};
    ++fed;
    if (fed < 3) return std::nullopt;
    const auto& before = looks[(fed - 3) % Looks].mean;
    Look& middle = looks[(fed - 2) % Looks];
    for (u32 cell = 0; cell < Cells; ++cell) {
        bool same = true;
        float down = 0, up = 0;
        for (u32 c = 0; c < 3; ++c) {
            const float a = before[cell * 3 + c], z = next.mean[cell * 3 + c], m = middle.mean[cell * 3 + c];
            same = same && std::abs(a - z) <= 3;
            down = std::max(down, std::min(a, z) - m);
            up = std::max(up, m - std::max(a, z));
        }
        if (!same || std::max(down, up) < 5) continue;
        ++middle.hit.cells;
        middle.hit.darker += down > up;
    }
    if (fed < Looks) return std::nullopt;
    // The picture 13 back, against the 6th to 12th before and after it.
    std::array<int, 14> around;
    const u64 at = fed - 14;
    for (u32 i = 0; i < 7; ++i) {
        around[i] = looks[(at - 6 - i) % Looks].hit.cells;
        around[7 + i] = looks[(at + 6 + i) % Looks].hit.cells;
    }
    std::ranges::nth_element(around, around.begin() + 10);
    const Hit& hit = looks[at % Looks].hit;
    return hit.cells - 2 * around[10] >= Least ? std::optional{hit} : std::nullopt;
}

Log& Get() {
    static auto* log = new Log; // never freed: the GPU's threads use it until the process ends
    return *log;
}

void Log::Start(std::filesystem::path folder_, std::string about_, void (*notice_)(const char*, int)) {
    folder = std::move(folder_);
    about = std::move(about_);
    notice = notice_;
    ring.resize(Kept);
    std::printf("Flash log: on, keeps the last %u pictures; F8 writes them to %s\n", Kept, folder.string().c_str());
    on = true;
}

void Log::Add(Event event, std::span<const u32> images, const char* reason) {
    std::scoped_lock lk{lock};
    if (now.events.size() >= MostEvents) {
        ++now.left_out;
        return;
    }
    if (reason) {
        auto it = std::ranges::find_if(reasons, [&](const char* r) { return r == reason || !std::strcmp(r, reason); });
        if (it == reasons.end() && reasons.size() < 255) it = reasons.insert(it, reason);
        event.reason = u8(it == reasons.end() ? 0 : it - reasons.begin());
    }
    event.images = u8(std::min<std::size_t>(images.size(), 255));
    now.images.insert(now.images.end(), images.begin(), images.begin() + event.images);
    now.events.push_back(event);
}

void Log::Image(Kind kind, u32 image, const ImageFact& fact, u32 flags, u32 from) {
    Add({.kind = kind, .ps = image, .vs = from, .count = fact.width, .instances = fact.height,
         .depth_control = fact.layers, .mask = flags});
    if (kind != Kind::ImageMade && kind != Kind::ImageRemoved) return;
    std::scoped_lock lk{lock};
    if (kind == Kind::ImageMade) {
        auto& entry = table[image] = fact;
        entry.made = number;
    } else if (const auto it = table.find(image); it != table.end()) {
        it->second.removed = std::max<u64>(number, 1);
    }
}

void Log::Values(u32 program, u32 slot, const void* data, u32 size) {
    const u32 head[3]{program, slot, size};
    std::scoped_lock lk{lock};
    const auto* h = reinterpret_cast<const u8*>(head);
    const auto* d = static_cast<const u8*>(data);
    now.values.insert(now.values.end(), h, h + sizeof head);
    now.values.insert(now.values.end(), d, d + size);
}

std::optional<u64> Log::EndPicture(u64 ms) {
    if (!On()) return std::nullopt;
    const u64 n = number;
    if (n == 0 && notice) notice("The flash log is on: press F8 right after you see a flash", 8000);
    if (writing) { // the ring is being written: this picture is dropped
        std::scoped_lock lk{lock};
        now.events.clear(), now.images.clear(), now.values.clear(), now.left_out = 0;
        number = n + 1;
        first = n + 1;
        return std::nullopt;
    }
    Kept_& kept = ring[n % Kept];
    {
        std::scoped_lock lk{lock};
        // Copies, so that each picture takes the memory it needs and not that of the fullest one before it.
        kept.events = std::vector(now.events), kept.images = std::vector(now.images), kept.values = std::vector(now.values);
        kept.ms = ms, kept.left_out = now.left_out, kept.seen = false;
        now.events.clear(), now.images.clear(), now.values.clear(), now.left_out = 0;
        if (n % Kept == 0) {
            std::erase_if(table, [&](const auto& e) { return e.second.removed && e.second.removed + Kept < n; });
        }
        number = n + 1;
    }
    if (pressed.exchange(false) && !stop) {
        stop = n + 1 + After;
        std::printf("Flash log: F8 at %s\n", Clock(ms, "%H:%M:%S").c_str());
    }
    if (stop && n + 1 >= stop) {
        const u64 to = n + 1, from = std::max(first, to > Kept ? to - Kept : 0);
        stop = 0;
        writing = true;
        std::thread([this, from, to] {
            // The last small copies are still on their way.
            for (int i = 0; i < 500 && landed < to; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(2));
            Write(from, to);
            writing = false;
        }).detach();
    }
    return n;
}

void Log::Picture(u64 picture, const u8* rgb) {
    Kept_& kept = ring[picture % Kept];
    std::memcpy(kept.rgb.data(), rgb, PictureBytes);
    kept.seen = true;
    landed = picture + 1;
    const auto hit = watch.Feed(picture, rgb);
    // At most one line in ten seconds and 40 in a session: falling leaves are found too.
    if (!hit || writing || tellings >= 40 || (told && hit->picture < told + Kept)) return;
    told = std::max<u64>(hit->picture, 1);
    ++tellings;
    const u64 ms = ring[hit->picture % Kept].ms;
    std::printf("Flash log: the picture of %s.%03d differs from the ones around it in %d of %u places, darker in %d\n",
                Clock(ms, "%H:%M:%S").c_str(), int(ms % 1000), hit->cells, Watch::Cells, hit->darker);
}

std::filesystem::path Log::Written() {
    std::scoped_lock lk{lock};
    return written;
}

void Log::Write(u64 from, u64 to) {
    mz_zip_archive zip{};
    bool ok = to > from && mz_zip_writer_init_heap(&zip, 0, 4 << 20);
    const auto put = [&](const std::string& name, const void* data, std::size_t size) {
        ok = ok && mz_zip_writer_add_mem(&zip, name.c_str(), data, size, MZ_BEST_SPEED);
    };
    std::string pictures = "# picture time ms-since-last events image-entries value-bytes left-out small-copy\n";
    u64 last = from < to ? ring[from % Kept].ms : 0;
    std::vector<u8> events, images, values, rgb;
    std::size_t memory = 0;
    for (u64 n = from; n < to; ++n) { // in parts of a second, so that little is copied at a time
        const Kept_& k = ring[n % Kept];
        Append(events, k.events), Append(images, k.images), Append(values, k.values);
        // As the difference from the picture before it in the part, which packs to half the size.
        const u8* before = rgb.empty() ? nullptr : ring[(n - 1) % Kept].rgb.data();
        for (u32 i = 0; i < PictureBytes; ++i) rgb.push_back(before ? u8(k.rgb[i] - before[i]) : k.rgb[i]);
        memory += k.events.capacity() * sizeof(Event) + k.images.capacity() * 4 + k.values.capacity() + PictureBytes;
        char line[160];
        std::snprintf(line, sizeof line, "%llu %s.%03d %lld %zu %zu %zu %llu %d\n", (unsigned long long)(n - from),
                      Clock(k.ms, "%H:%M:%S").c_str(), int(k.ms % 1000), (long long)(k.ms - last), k.events.size(),
                      k.images.size(), k.values.size(), (unsigned long long)k.left_out, int(k.seen));
        pictures += line;
        last = k.ms;
        const u64 done = n - from + 1;
        if (done % 60 && n + 1 < to) continue;
        char part[16];
        std::snprintf(part, sizeof part, "-%02u.bin", unsigned((done - 1) / 60));
        put(std::string("events") + part, events.data(), events.size());
        put(std::string("images") + part, images.data(), images.size());
        put(std::string("values") + part, values.data(), values.size());
        put(std::string("small") + part, rgb.data(), rgb.size());
        events.clear(), images.clear(), values.clear(), rgb.clear();
    }
    std::string table_text = "# image address width height layers levels format made removed\n", reason_text;
    {
        std::scoped_lock lk{lock};
        const auto at = [&](u64 n) { return n <= from ? 0ull : (unsigned long long)(n - from); };
        for (const auto& [id, f] : table) {
            if (f.removed && f.removed < from) continue;
            char line[160];
            std::snprintf(line, sizeof line, "%u %llx %u %u %u %u %u %llu %s\n", id, (unsigned long long)f.address, f.width,
                          f.height, f.layers, f.levels, f.format, at(f.made),
                          f.removed ? std::to_string(at(f.removed)).c_str() : "-");
            table_text += line;
        }
        for (const char* reason : reasons) reason_text += std::string(reason) + "\n";
    }
    char head[256];
    std::snprintf(head, sizeof head, "flash log %u\npictures %llu\nsmall %u %u\nevent-bytes %zu\nabout ", Version,
                  (unsigned long long)(to - from), Width, Height, sizeof(Event));
    const std::string read_me = head + about +
        "\nHow the last seconds of pictures were drawn. tools/flash_log.py of the port's runtime reads this file.\n";
    put("read-me.txt", read_me.data(), read_me.size());
    put("pictures.txt", pictures.data(), pictures.size());
    put("image-table.txt", table_text.data(), table_text.size());
    put("reasons.txt", reason_text.data(), reason_text.size());

    void* data{};
    std::size_t size{};
    ok = ok && mz_zip_writer_finalize_heap_archive(&zip, &data, &size);
    const u64 when = to > from ? ring[(to - 1) % Kept].ms : 0;
    const auto path = folder / ("flash-" + Clock(when, "%Y%m%d-%H%M%S") + ".zip");
    if (ok) {
        std::error_code ec;
        std::filesystem::create_directories(folder, ec);
        std::ofstream file(path, std::ios::binary);
        file.write(static_cast<const char*>(data), std::streamsize(size));
        file.close();
        ok = file.good();
        if (!ok) std::filesystem::remove(path, ec);
    }
    if (data) mz_free(data);
    if (zip.m_zip_mode != MZ_ZIP_MODE_INVALID) mz_zip_writer_end(&zip);
    if (ok) {
        std::printf("Flash log: %llu pictures written to %s (%.1f MB; %.0f MB in memory)\n", (unsigned long long)(to - from),
                    path.string().c_str(), double(size) / 1e6, double(memory) / 1e6);
        std::scoped_lock lk{lock};
        written = path;
    } else {
        std::printf("Flash log: could not write %s\n", path.string().c_str());
    }
    if (notice) notice(ok ? "Flash log saved. It is running again." : "The flash log could not be saved (is the drive full?)", 5000);
}

} // namespace ResogunFlashLog
