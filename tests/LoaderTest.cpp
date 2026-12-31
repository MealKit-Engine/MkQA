// The loader reads reports on its own thread: every report comes out once, the picked one first and with its screenshot.
#include "Loader.h"

#include <mkcontract/Files.h>

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace mkqa;
using namespace mkqa::tool;

namespace {

int g_failed = 0;
#define CHECK(x)                                                       \
    do {                                                               \
        if (!(x)) {                                                    \
            std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
            ++g_failed;                                                \
        }                                                              \
    } while (0)

void put(std::string& out, uint64_t v, int bytes) {
    for (int i = 0; i < bytes; ++i) out += static_cast<char>(i < 8 ? v >> (8 * i) : 0); // wider fields are zeros
}

uint32_t crcOf(const std::string& data) { return SDL_crc32(0, data.data(), data.size()); }

// A stored zip with one file
std::string zipOf(const std::string& name, const std::string& data) {
    std::string header, out, central;
    put(header, 20, 2), put(header, 0, 8), put(header, crcOf(data), 4), put(header, data.size(), 4), put(header, data.size(), 4), put(header, name.size(), 2), put(header, 0, 2);
    put(out, 0x04034b50, 4);
    out += header + name + data;
    put(central, 0x02014b50, 4), put(central, 20, 2);
    central += header;
    put(central, 0, 14); // comment, disk, attributes, the entry's offset
    central += name;
    const size_t start = out.size();
    out += central;
    put(out, 0x06054b50, 4), put(out, 0, 4), put(out, 1, 2), put(out, 1, 2), put(out, central.size(), 4), put(out, start, 4), put(out, 0, 2);
    return out;
}

} // namespace

int main() {
    const fs::path root = fs::temp_directory_path() / "mkqa_loader_test";
    std::error_code ec;
    fs::remove_all(root, ec);
    std::string png;
    {
        SDL_Surface* picture = SDL_CreateSurface(6, 4, SDL_PIXELFORMAT_RGBA32);
        SDL_IOStream* io = SDL_IOFromDynamicMem();
        CHECK(picture && io && SDL_SavePNG_IO(picture, io, false));
        png.resize(static_cast<size_t>(SDL_TellIO(io)));
        SDL_SeekIO(io, 0, SDL_IO_SEEK_SET);
        SDL_ReadIO(io, png.data(), png.size());
        SDL_CloseIO(io);
        SDL_DestroySurface(picture);
    }
    const std::string game = mkcontract::utf8Of(root);
    for (int i = 0; i < 20; ++i) {
        char name[64];
        std::snprintf(name, sizeof(name), "bugreports/2026-01-01_10-%02d.zip", i);
        CHECK(mkcontract::writeFile(mkcontract::joinPath(game, name), i == 5 ? std::string("not a zip") : zipOf("screenshot.png", png)));
    }
    const std::vector<Entry> entries = listEntries(game);
    CHECK(entries.size() == 20);

    Loader loader;
    CHECK(!loader.busy());
    loader.load(entries);
    loader.pick(entries[18]);
    loader.pick(entries[19]); // 18 is still read, as one of the list
    CHECK(loader.busy());
    loader.wait();
    CHECK(loader.busy()); // read, not taken yet
    std::vector<Loader::Loaded> done = loader.takeLoaded();
    CHECK(!loader.busy() && loader.takeLoaded().empty());
    int broken = 0;
    for (const Entry& e : entries) { // once each; the last pick twice at most, when the list got to it first
        const auto count = std::count_if(done.begin(), done.end(), [&](const Loader::Loaded& l) { return l.report.entry.path == e.path; });
        CHECK(count == 1 || (count == 2 && (e.path == entries[18].path || e.path == entries[19].path)));
    }
    size_t at = done.size();
    for (size_t i = 0; i < done.size(); ++i) {
        const Loader::Loaded& l = done[i];
        CHECK(l.report.loaded && l.report.screenshot.empty());
        CHECK(l.picked || !l.screenshot);
        broken += !l.report.error.empty();
        if (l.report.error.empty()) CHECK(l.report.hasScreenshot);
        if (!l.picked || l.report.entry.path != entries[19].path) continue;
        at = i;
        CHECK(l.screenshot && l.screenshot->w == 6 && l.screenshot->h == 4);
    }
    CHECK(broken == 1);
    CHECK(at < 5); // not after the whole list

    loader.load(entries);
    loader.load({entries[0]}); // the rest isn't wanted any more
    loader.wait();
    done = loader.takeLoaded();
    CHECK(!done.empty() && done.size() < 20 && done.back().report.entry.path == entries[0].path);
    loader.load(entries); // ends while there is work left

    fs::remove_all(root, ec);
    std::printf(g_failed ? "mkqa_loader_test: %d failed\n" : "mkqa_loader_test: ok\n", g_failed);
    return g_failed ? 1 : 0;
}
