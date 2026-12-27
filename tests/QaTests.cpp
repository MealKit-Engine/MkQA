// mkqa tests: zip reading, recordings, the report list and reports, projects. Builds a fake game folder in the temp folder.
#include "Strings.h"

#include <mkkit/StringsTest.h>
#include "mkqa/Reports.h"
#include "mkqa/Tests.h"

#include <mkcontract/Files.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace mkqa;

namespace {

int g_failures = 0;
#define CHECK(x)                                                                \
    do {                                                                        \
        if (!(x)) {                                                             \
            std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #x);          \
            ++g_failures;                                                       \
        }                                                                       \
    } while (0)

std::string str(const fs::path& p) { return p.string(); }

void put(std::vector<uint8_t>& out, uint64_t v, int bytes) {
    for (int i = 0; i < bytes; ++i) out.push_back(static_cast<uint8_t>(v >> (8 * i)));
}

uint32_t crc32(const std::vector<uint8_t>& d) {
    uint32_t c = 0xFFFFFFFFu;
    for (uint8_t b : d) {
        c ^= b;
        for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
    }
    return c ^ 0xFFFFFFFFu;
}

// Stored zip like the engine's core/Zip.cpp writes (method: 0 stored, 8 to fake a compressed entry)
std::vector<uint8_t> zip(const std::vector<std::pair<std::string, std::vector<uint8_t>>>& files, uint16_t method = 0) {
    std::vector<uint8_t> out, central;
    for (const auto& [name, data] : files) {
        const uint32_t offset = static_cast<uint32_t>(out.size());
        const uint32_t crc = crc32(data);
        const uint32_t size = static_cast<uint32_t>(data.size());
        put(out, 0x04034b50, 4);
        put(out, 20, 2);
        put(out, 0x0800, 2);
        put(out, method, 2);
        put(out, 0, 4);
        put(out, crc, 4);
        put(out, size, 4);
        put(out, size, 4);
        put(out, name.size(), 2);
        put(out, 0, 2);
        out.insert(out.end(), name.begin(), name.end());
        out.insert(out.end(), data.begin(), data.end());
        put(central, 0x02014b50, 4);
        put(central, 20, 2);
        put(central, 20, 2);
        put(central, 0x0800, 2);
        put(central, method, 2);
        put(central, 0, 4);
        put(central, crc, 4);
        put(central, size, 4);
        put(central, size, 4);
        put(central, name.size(), 2);
        put(central, 0, 2);
        put(central, 0, 2);
        put(central, 0, 2);
        put(central, 0, 2);
        put(central, 0, 4);
        put(central, offset, 4);
        central.insert(central.end(), name.begin(), name.end());
    }
    const uint32_t centralOffset = static_cast<uint32_t>(out.size());
    out.insert(out.end(), central.begin(), central.end());
    put(out, 0x06054b50, 4);
    put(out, 0, 4);
    put(out, files.size(), 2);
    put(out, files.size(), 2);
    put(out, central.size(), 4);
    put(out, centralOffset, 4);
    put(out, 0, 2);
    return out;
}

// Input recording version 3: players, seed, ticks with commandBytes of commands each
std::vector<uint8_t> recording(uint32_t players, uint64_t seed, uint32_t ticks, uint32_t commandBytes = 0) {
    std::vector<uint8_t> out = {'M', 'K', 'I', 'N', 'P', 'U', 'T', '1'};
    put(out, 3, 4);
    put(out, players, 4);
    put(out, seed, 8);
    put(out, 0, 4);
    put(out, 0, 4);
    put(out, 0xABCDEFull, 8);
    for (uint32_t p = 0; p < players; ++p) {
        put(out, 2, 1); // 2-byte loadout
        put(out, p, 2);
    }
    for (uint32_t t = 0; t < ticks; ++t) {
        out.insert(out.end(), players * 8, static_cast<uint8_t>(t));
        put(out, commandBytes, 2);
        out.insert(out.end(), commandBytes, 7);
        put(out, t * 31, 8);
    }
    return out;
}

std::vector<uint8_t> bytes(const std::string& s) { return std::vector<uint8_t>(s.begin(), s.end()); }

void write(const fs::path& path, const std::vector<uint8_t>& data) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
}

const uint8_t kPackedAgain[] = {
    0x50, 0x4b, 0x03, 0x04, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x21, 0x5c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x07, 0x00, 0x00, 0x00, 0x72, 0x65, 0x70, 0x6f, 0x72, 0x74, 0x2f, 0x50, 0x4b, 0x03, 0x04, 0x14, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00,
    0x00, 0x21, 0x5c, 0x43, 0x4d, 0xec, 0x1e, 0x3f, 0x00, 0x00, 0x00, 0xc2, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x00, 0x00, 0x72, 0x65, 0x70, 0x6f, 0x72,
    0x74, 0x2f, 0x69, 0x6e, 0x66, 0x6f, 0x2e, 0x74, 0x78, 0x74, 0x53, 0x56, 0xf0, 0x4d, 0x4d, 0xcc, 0xf1, 0xce, 0x2c, 0x51, 0x48, 0x2a, 0x4d, 0x57,
    0x28, 0x4a, 0x2d, 0xc8, 0x2f, 0x2a, 0xe1, 0xca, 0xcb, 0x2f, 0x49, 0x55, 0xb0, 0x55, 0x28, 0x48, 0x4c, 0xce, 0x4e, 0x4d, 0x51, 0x48, 0x4c, 0x4f,
    0xcc, 0xcc, 0xe3, 0x2a, 0xc9, 0x4c, 0xce, 0x06, 0x8a, 0x19, 0x1b, 0x70, 0x29, 0x2b, 0xa4, 0x65, 0xe6, 0xe4, 0xa4, 0x16, 0x0d, 0x0e, 0x8a, 0x0b,
    0x00, 0x50, 0x4b, 0x03, 0x04, 0x14, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x21, 0x5c, 0xcc, 0x03, 0x58, 0xbd, 0xaf, 0x00, 0x00, 0x00, 0xfb,
    0x02, 0x00, 0x00, 0x11, 0x00, 0x00, 0x00, 0x72, 0x65, 0x70, 0x6f, 0x72, 0x74, 0x2f, 0x72, 0x65, 0x70, 0x6c, 0x61, 0x79, 0x2e, 0x72, 0x65, 0x63,
    0x6d, 0xd0, 0x21, 0x0c, 0x81, 0x51, 0x14, 0xc5, 0xf1, 0x7b, 0xdf, 0x7d, 0xdb, 0x17, 0x45, 0x8d, 0x26, 0xda, 0x14, 0x8d, 0x26, 0x98, 0x7d, 0x26,
    0xf8, 0x1a, 0x4d, 0x14, 0x35, 0x9a, 0x28, 0x6a, 0x34, 0x91, 0xa6, 0xd1, 0x44, 0x41, 0x10, 0x35, 0x51, 0x23, 0x6a, 0x98, 0xdd, 0xe2, 0x1c, 0xff,
    0xed, 0xed, 0x6d, 0x67, 0x7b, 0xbf, 0xf0, 0xd2, 0x56, 0xb3, 0xdd, 0xc9, 0xba, 0x15, 0x13, 0x11, 0xfd, 0x9c, 0x44, 0x7e, 0xbb, 0x9f, 0x36, 0xdf,
    0x3b, 0xc8, 0x9f, 0xd4, 0x13, 0x29, 0xfa, 0x12, 0x3c, 0x91, 0xba, 0x2f, 0xe6, 0x89, 0xf4, 0xe9, 0xfd, 0x84, 0x9c, 0x25, 0x39, 0x7b, 0x72, 0x2e,
    0xe4, 0x3c, 0xc9, 0xc9, 0x2b, 0x3a, 0x55, 0x45, 0x27, 0x53, 0x74, 0x46, 0x8a, 0xce, 0x9c, 0x9c, 0x2d, 0x39, 0x67, 0x72, 0x1e, 0xe4, 0xe4, 0x02,
    0x3a, 0xe5, 0x80, 0x4e, 0x4a, 0x7f, 0x3c, 0x0c, 0xe8, 0xcc, 0xc8, 0x59, 0x93, 0x73, 0x24, 0xe7, 0x46, 0x4e, 0x62, 0xe8, 0x94, 0x0c, 0x9d, 0x86,
    0xa1, 0x33, 0x30, 0x74, 0xa6, 0xe4, 0xac, 0xc8, 0x39, 0x90, 0x73, 0x25, 0xe7, 0x45, 0x4e, 0x21, 0xa2, 0x53, 0x8b, 0xe8, 0xf4, 0x22, 0x3a, 0xe3,
    0x88, 0xce, 0x82, 0x9c, 0x9d, 0x2f, 0x6f, 0x50, 0x4b, 0x03, 0x04, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x21, 0x5c, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x00, 0x00, 0x00, 0x72, 0x65, 0x70, 0x6f, 0x72, 0x74, 0x2f, 0x6c, 0x6f, 0x67, 0x2e,
    0x74, 0x78, 0x74, 0x50, 0x4b, 0x01, 0x02, 0x14, 0x03, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x21, 0x5c, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x01, 0x00, 0x00, 0x00,
    0x00, 0x72, 0x65, 0x70, 0x6f, 0x72, 0x74, 0x2f, 0x50, 0x4b, 0x01, 0x02, 0x14, 0x03, 0x14, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x21, 0x5c,
    0x43, 0x4d, 0xec, 0x1e, 0x3f, 0x00, 0x00, 0x00, 0xc2, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x80, 0x01, 0x25, 0x00, 0x00, 0x00, 0x72, 0x65, 0x70, 0x6f, 0x72, 0x74, 0x2f, 0x69, 0x6e, 0x66, 0x6f, 0x2e, 0x74, 0x78, 0x74, 0x50, 0x4b, 0x01,
    0x02, 0x14, 0x03, 0x14, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x21, 0x5c, 0xcc, 0x03, 0x58, 0xbd, 0xaf, 0x00, 0x00, 0x00, 0xfb, 0x02, 0x00,
    0x00, 0x11, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x01, 0x91, 0x00, 0x00, 0x00, 0x72, 0x65, 0x70, 0x6f, 0x72,
    0x74, 0x2f, 0x72, 0x65, 0x70, 0x6c, 0x61, 0x79, 0x2e, 0x72, 0x65, 0x63, 0x50, 0x4b, 0x01, 0x02, 0x14, 0x03, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x21, 0x5c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x80, 0x01, 0x6f, 0x01, 0x00, 0x00, 0x72, 0x65, 0x70, 0x6f, 0x72, 0x74, 0x2f, 0x6c, 0x6f, 0x67, 0x2e, 0x74, 0x78, 0x74,
    0x50, 0x4b, 0x05, 0x06, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0x04, 0x00, 0xed, 0x00, 0x00, 0x00, 0x9b, 0x01, 0x00, 0x00, 0x00, 0x00,
};

void testRecording() {
    Recording r = readRecording(recording(2, 12345, 10, 3));
    CHECK(r.valid);
    CHECK(r.version == 3);
    CHECK(r.players == 2);
    CHECK(r.seed == 12345);
    CHECK(r.contentHash == 0xABCDEF);
    CHECK(r.ticks == 10);
    std::vector<uint8_t> cut = recording(1, 1, 5);
    cut.resize(cut.size() - 3); // half-written last tick (game still running / crashed) is not counted
    CHECK(readRecording(cut).ticks == 4);
    CHECK(!readRecording(bytes("hello")).valid);
    std::vector<uint8_t> bad = recording(1, 1, 1);
    bad[12] = 9; // 9 players
    CHECK(!readRecording(bad).valid);
}

void testZip(const fs::path& root) {
    write(root / "a.zip", zip({{"x.txt", bytes("hello")}, {"y.bin", {1, 2, 3}}}));
    std::vector<ZipEntry> files;
    std::string error;
    CHECK(readZip(str(root / "a.zip"), files, error));
    CHECK(files.size() == 2 && files[0].name == "x.txt" && files[1].data.size() == 3);
    write(root / "b.zip", zip({{"x.txt", bytes("hello")}}, 8));
    CHECK(!readZip(str(root / "b.zip"), files, error));
    CHECK(error.find("broken") != std::string::npos); // "hello" isn't deflate data
    write(root / "b.zip", zip({{"x.txt", bytes("hello")}}, 12));
    CHECK(!readZip(str(root / "b.zip"), files, error) && error.find("method 12") != std::string::npos);
    std::vector<uint8_t> secret = zip({{"x.txt", bytes("hello")}});
    secret[30 + 5 + 5 + 8] |= 1; // the flags in the directory
    write(root / "b.zip", secret);
    CHECK(!readZip(str(root / "b.zip"), files, error) && error.find("encrypted") != std::string::npos);

    // As Python's zipfile packs it: a folder, a deflated info.txt and replay.rec in it, an empty stored file
    write(root / "again.zip", {std::begin(kPackedAgain), std::end(kPackedAgain)});
    CHECK(readZip(str(root / "again.zip"), files, error) && files.size() == 4 && files[1].compressed && files[1].name == "report/info.txt");
    bool repacked = false;
    CHECK(readReportFiles(str(root / "again.zip"), files, repacked, error) && repacked && files.size() == 3 && files[0].name == "info.txt");
    Entry entry;
    Report report;
    CHECK(fileEntry(str(root / "again.zip"), entry, error) && entry.kind == Kind::Bug && loadReport(entry, report));
    CHECK(report.repacked && report.value("note") == "packed again" && report.recording.valid && report.recording.ticks == 40);
    // The editor gets a copy the engine reads: stored, under the plain names
    std::string path;
    CHECK(editorFile(report, path, error) && path != entry.path && readZip(path, files, error));
    CHECK(files.size() == 2 && files[0].name == "info.txt" && files[1].name == "replay.rec" && !files[0].compressed && !files[1].compressed);
    CHECK(files.size() == 2 && readRecording(files[1].data).ticks == 40);
    fs::remove(path);
    // Broken anywhere: an error, never a crash
    for (size_t i = 0; i < std::size(kPackedAgain); ++i) {
        std::vector<uint8_t> bad(std::begin(kPackedAgain), std::end(kPackedAgain));
        bad[i] ^= 0xFF;
        write(root / "bad.zip", bad);
        readZip(str(root / "bad.zip"), files, error);
        bad.resize(i);
        write(root / "bad.zip", bad);
        CHECK(!readZip(str(root / "bad.zip"), files, error));
    }
    std::vector<uint8_t> broken = zip({{"x.txt", bytes("hello")}});
    broken[36] ^= 0xFF; // data byte (30-byte header + "x.txt") → CRC mismatch
    write(root / "c.zip", broken);
    CHECK(!readZip(str(root / "c.zip"), files, error));
    write(root / "d.zip", bytes("not a zip"));
    CHECK(!readZip(str(root / "d.zip"), files, error));
}

void testReports(const fs::path& root) {
    const fs::path game = root / "game";
    const std::string info = "# MealKit bug report\nengine = 0.7.2\ncommit = abc\nscene = scenes/arena.scene\nnote = falls through the floor\ntick = 300\n"
                             "players = 2\n";
    write(game / "bugreports" / "2026-10-28_13-53.zip",
          zip({{"info.txt", bytes(info)}, {"replay.rec", recording(2, 7, 300)}, {"log.txt", bytes("line 1\nline 2\n")},
               {"screenshot.png", {0x89, 'P', 'N', 'G'}}}));
    write(game / "bugreports" / "2026-10-28_13-53-2.zip", zip({{"info.txt", bytes("# MealKit bug report\nnote = second\n")}}));
    write(game / "bugreports" / "new.zip", zip({}));
    write(game / "crash" / "2026-11-01_09-00.zip",
          zip({{"info.txt", bytes("# MealKit crash report\ntick = 12\n")}, {"crash.txt", bytes("exception = c0000005\n")},
               {"crash.dmp", std::vector<uint8_t>(100, 0)}, {"replay.rec", recording(1, 1, 12)}}));
    write(game / "replays" / "2026-10-29_20-47.rec", recording(1, 5, 60));
    write(game / "replays" / "current.rec", recording(1, 5, 1));
    write(game / "replays" / "notes.txt", bytes("x"));

    const std::vector<Entry> list = listEntries(str(game));
    CHECK(list.size() == 4);
    if (list.size() == 4) {
        CHECK(list[0].kind == Kind::Crash && list[0].stamp == "2026-11-01 09:00");
        CHECK(list[1].kind == Kind::Replay);
        CHECK(list[2].name == "2026-10-28_13-53-2"); // same minute: -2 is newer
        CHECK(list[3].name == "2026-10-28_13-53");
    }
    CHECK(listEntries(str(root / "missing")).empty());

    Report r;
    CHECK(list.size() == 4 && loadReport(list[3], r));
    CHECK(r.header == "MealKit bug report");
    CHECK(r.value("note") == "falls through the floor");
    CHECK(r.value("tick") == "300");
    CHECK(r.value("nothing").empty());
    CHECK(r.log == "line 1\nline 2\n");
    CHECK(r.screenshot.size() == 4);
    CHECK(r.recording.valid && r.recording.ticks == 300 && r.recording.players == 2);
    CHECK(r.summaryText().find("note = falls through the floor") != std::string::npos);

    CHECK(list.size() == 4 && loadReport(list[0], r));
    CHECK(r.hasDump && r.dumpBytes == 100);
    CHECK(r.crash == "exception = c0000005\n");
    CHECK(r.summaryText().find("exception = c0000005") != std::string::npos);

    CHECK(list.size() == 4 && loadReport(list[1], r));
    CHECK(r.recording.valid && r.recording.ticks == 60 && r.info.empty());

    // A new look at the folder loads only what changed
    std::vector<Report> kept;
    for (const Entry& e : list) loadReport(e, kept.emplace_back());
    std::vector<Entry> later = list;
    if (later.size() == 4) {
        later[1].bytes += 8; // still being written at the last look
        later.erase(later.begin());
        later.push_back(list[0]); // elsewhere in the list
        later.push_back(list[0]);
        later.back().path += ".new";
        kept = keepLoaded(later, std::move(kept));
        CHECK(kept.size() == 5 && !kept[0].loaded && kept[1].loaded && kept[2].loaded && kept[3].loaded && !kept[4].loaded);
        CHECK(kept[2].value("note") == "falls through the floor" && kept[3].hasDump && kept[4].entry.path == later[4].path);
    }

    std::string error;
    CHECK(list.size() == 4 && removeEntry(list[2], error));
    CHECK(listEntries(str(game)).size() == 3);
    CHECK(list.size() == 4 && !removeEntry(list[2], error));
}

// A minidump as MiniDumpWriteDump lays it out: an exception stream and two modules
std::vector<uint8_t> dump(uint32_t code, uint64_t address, uint64_t base, uint32_t stamp) {
    std::vector<uint8_t> out = {'M', 'D', 'M', 'P'};
    put(out, 0xA793, 4);
    put(out, 2, 4);  // streams
    put(out, 32, 4); // directory
    put(out, 0, 8), put(out, 0, 8);
    const uint32_t exception = 32 + 24, modules = exception + 168, names = modules + 4 + 2 * 108;
    put(out, 6, 4), put(out, 168, 4), put(out, exception, 4);
    put(out, 4, 4), put(out, 4 + 2 * 108, 4), put(out, modules, 4);
    put(out, 77, 4), put(out, 0, 4); // thread, alignment
    put(out, code, 4), put(out, 0, 4), put(out, 0, 8), put(out, address, 8);
    out.resize(modules, 0);
    put(out, 2, 4);
    const std::string paths[2] = {"C:\\Games\\Game.exe", "C:\\Windows\\System32\\ucrtbase.dll"};
    uint32_t name = names;
    for (int i = 0; i < 2; ++i) {
        put(out, i ? 0x7FF900000000ull : base, 8), put(out, 0x100000, 4), put(out, 0, 4), put(out, stamp, 4), put(out, name, 4);
        out.resize(out.size() + 108 - 24, 0);
        name += 4 + static_cast<uint32_t>(paths[i].size()) * 2 + 2;
    }
    for (const std::string& path : paths) {
        put(out, path.size() * 2, 4);
        for (const char c : path) put(out, static_cast<uint8_t>(c), 2);
        put(out, 0, 2);
    }
    return out;
}

void testCrashes(const fs::path& root) {
    const auto load = [&](const char* name, const std::string& crash, const std::string& log, const std::vector<uint8_t>& dmp) {
        std::vector<std::pair<std::string, std::vector<uint8_t>>> files = {{"info.txt", bytes("# MealKit crash report\n")}, {"crash.txt", bytes(crash)}, {"log.txt", bytes(log)}};
        if (!dmp.empty()) files.push_back({"crash.dmp", dmp});
        const fs::path path = root / "crashes" / name;
        write(path, zip(files));
        Entry e;
        e.kind = Kind::Crash;
        e.path = str(path);
        Report r;
        CHECK(loadReport(e, r));
        return r;
    };
    const std::string access = "exception = c0000005\naddress = 0\n", abort = "exception = e0000ab0 (abort)\naddress = 0\n";
    std::vector<Report> all;
    // The program is loaded elsewhere each run: the same place in it is the same crash
    all.push_back(load("a.zip", access, "", dump(0xC0000005u, 0x7FF600001A2Bull, 0x7FF600000000ull, 5)));
    all.push_back(load("b.zip", access, "", dump(0xC0000005u, 0x7FF700001A2Bull, 0x7FF700000000ull, 5)));
    all.push_back(load("c.zip", access, "", dump(0xC0000005u, 0x7FF700001A2Cull, 0x7FF700000000ull, 5))); // another place
    all.push_back(load("d.zip", access, "", dump(0xC0000005u, 0x7FF700001A2Bull, 0x7FF700000000ull, 6))); // another build
    CHECK(all[0].crashSite == "c0000005 at Game.exe+0x1a2b");
    CHECK(sameCrash(all, 0) == std::vector<size_t>({0, 1}) && sameCrash(all, 1) == std::vector<size_t>({0, 1}));
    const std::vector<CrashGroup> groups = crashGroups(all);
    CHECK(groups.size() == 4 && groups[0].newest == 0 && groups[0].count == 2 && groups[1].newest == 0 && groups[1].count == 2);
    CHECK(groups.size() == 4 && groups[2].newest == 2 && groups[2].count == 1);
    CHECK(sameCrash(all, 2).size() == 1 && sameCrash(all, 3).size() == 1);
    // Inside a Windows library: named, not compared. No module at the address: the reason alone
    all = {load("e.zip", access, "", dump(0xC0000005u, 0x7FF900000010ull, 0x7FF700000000ull, 5)), load("f.zip", access, "", dump(0xC0000005u, 0x7FF900000010ull, 0x7FF700000000ull, 5)),
           load("g.zip", access, "", dump(0xC0000005u, 0, 0x7FF700000000ull, 5)), load("h.zip", access, "", {'M', 'D', 'M', 'P'})};
    CHECK(all[0].crashSite == "c0000005 at ucrtbase.dll+0x10" && sameCrash(all, 0).size() == 1);
    CHECK(all[2].crashSite == "c0000005" && all[2].crashKey.empty() && all[3].crashSite == "c0000005");
    // An abort, or a system without dumps: what the log said last
    const std::string assertion = "[   1.000][INFO ] start\n[  12.345][ERROR] Assertion failed: p (Level.cpp:42)\n";
    all = {load("i.zip", abort, assertion, dump(0xE0000AB0u, 0x7FF900000010ull, 0x7FF700000000ull, 5)), load("j.zip", abort, "[  99.000][ERROR] Assertion failed: p (Level.cpp:42)\n", {}),
           load("k.zip", abort, "[   2.000][ERROR] Assertion failed: p (Level.cpp:43)\n", {}), load("l.zip", "signal = 11\n", "[   2.000][ERROR] no row 17\n", {}),
           load("m.zip", "signal = 11\n", "[   3.000][ERROR] no row 4\n", {}), load("n.zip", "signal = 11\n", "", {}), load("o.zip", "signal = 11\n", "", {}),
           load("p.zip", "signal = 11\n", "[   2.000][ERROR] no row 17\na\nb\nc\nd\ne\n", {})};
    CHECK(all[0].crashSite == "e0000ab0 (abort): Assertion failed: p (Level.cpp:42)");
    CHECK(sameCrash(all, 0) == std::vector<size_t>({0, 1}) && sameCrash(all, 2).size() == 1);
    CHECK(sameCrash(all, 3) == std::vector<size_t>({3, 4}) && all[3].crashSite == "signal 11: no row 17");
    CHECK(sameCrash(all, 5).size() == 1 && all[5].crashSite == "signal 11"); // a bare signal says too little
    CHECK(all[7].crashKey.empty());                                          // an error long before the crash isn't its reason
    // A tool's report (MkKit Crash.h) without a dump names its place
    all = {load("q.zip", "signal = 11\nplace = MkFx+0x1a2b\n", "[   2.000][ERROR] no file\n", {}), load("r.zip", "signal = 11\nplace = MkFx+0x1a2b\n", "", {}),
           load("s.zip", "signal = 11\nplace = MkFx+0x1a2c\n", "", {})};
    CHECK(all[0].crashSite == "signal 11 at MkFx+0x1a2b");
    CHECK(sameCrash(all, 0) == std::vector<size_t>({0, 1}) && sameCrash(all, 2).size() == 1);
}

void testJunit() {
    const std::string x = junitXml("My \"Game\"", {{"jump", true, 0.5, {}, "x"}, {"fall", false, 0.25, "3: hp < 0 & dead\nsecond", "out\x01put"}});
    CHECK(x.find("<testsuite name=\"My &quot;Game&quot;\" tests=\"2\" failures=\"1\" time=\"0.750\">") != std::string::npos);
    CHECK(x.find("name=\"jump\" time=\"0.500\"/>") != std::string::npos);
    CHECK(x.find("<failure message=\"3: hp &lt; 0 &amp; dead\">3: hp &lt; 0 &amp; dead\nsecond</failure>") != std::string::npos);
    CHECK(x.find("<system-out>output</system-out>") != std::string::npos);
    // From the results: the file's name, the failures as one message, one that didn't run as skipped
    ScenarioResult failed = parseScenarioOutput("SCENARIO FAIL a.scenario:3 x\nSCENARIO FAIL a.scenario:4 y\nSCENARIO FAIL a.scenario failed=2/4\n", 6);
    failed.seconds = 1.5;
    const TestCase c = testCase("tests/a.scenario", failed);
    CHECK(c.name == "a" && !c.passed && !c.skipped && c.seconds == 1.5 && c.message == "a.scenario:3 x\na.scenario:4 y");
    CHECK(testCase(parseMpTestOutput("PASS: 4 peers\n", 0)).passed && testCase(MpTestResult{}).skipped);
    const std::string y = junitXml("g", {c, testCase("tests/b.scenario", ScenarioResult{})});
    CHECK(y.find("tests=\"2\" failures=\"1\" skipped=\"1\"") != std::string::npos && y.find("name=\"b\" time=\"0.000\"><skipped/></testcase>") != std::string::npos);
}

void testProject(const fs::path& root) {
    const fs::path p = root / "proj";
    write(p / "mealkit.project", bytes("# x\n@format project 1\nname mygame\nengine " + str(root / "engine") + "\ntickRate 60\n"));
    Project project;
    CHECK(readProject(str(p), project));
    CHECK(project.valid && project.name == "mygame" && project.tickRate == 60);
    CHECK(mkcontract::sameDirectory(project.engine, str(root / "engine")));
    CHECK(editorExe(project.engine).empty());
#if defined(_WIN32)
    write(root / "engine" / "build" / "windows" / "Editor" / "bin" / "MkEditor.exe", bytes("x"));
#elif defined(__APPLE__)
    write(root / "engine" / "build" / "macos" / "Editor" / "bin" / "MkEditor", bytes("x"));
#else
    write(root / "engine" / "build" / "linux" / "Editor" / "bin" / "MkEditor", bytes("x"));
#endif
    const std::string editor = editorExe(project.engine);
    CHECK(!editor.empty());
    const std::vector<std::string> args = editorReplayArgs(editor, project, "r.zip");
    CHECK(args.size() == 5 && args[1] == "--project" && args[4] == "r.zip");

    write(root / "repo" / "mealkit.project", bytes("name sandbox\n"));
    CHECK(readProject(str(root / "repo"), project));
    CHECK(project.tickRate == 30);
    CHECK(mkcontract::sameDirectory(project.engine, project.directory)); // no engine line: the engine repo itself
    CHECK(!readProject(str(root / "nothing"), project));
    // A relative engine line is read from the project folder, not from where MkQA was started
    write(root / "games" / "near" / "mealkit.project", bytes("name near\nengine ../../engine\n"));
    CHECK(readProject(str(root / "games" / "near"), project) && mkcontract::sameDirectory(project.engine, str(root / "engine")));

    CHECK(fs::path(gameFolder("mygame")).filename() == "mygame" || std::getenv("MEALKIT_GAME_DIR"));
    CHECK(fs::path(gameFolder("")).filename() == "MealKitGame" || std::getenv("MEALKIT_GAME_DIR"));
}

void testTests(const fs::path& root) {
    // A run that was ended by its limit failed, whatever it printed until then
    const ScenarioResult ended = scenarioResult("SCENARIO ok a.scenario checks=3\n", 0, 600.0, 600), passed = scenarioResult("SCENARIO ok a.scenario checks=3\n", 0, 1.5, 0);
    CHECK(ended.state == ScenarioResult::State::Failed && !ended.failures.empty() && ended.failures[0] == timeoutMessage(600));
    CHECK(passed.state == ScenarioResult::State::Passed && passed.failures.empty() && passed.seconds == 1.5);
    const MpTestResult endedGame = mpTestResult("", 1, 90.0, 90);
    CHECK(!endedGame.passed && endedGame.line == "FAIL: " + timeoutMessage(90) && endedGame.seconds == 90.0);

    // Build root: a project with build.bat, an engine sample (samples/<name> of a repo with engine/src/mealkit), else the folder
    const fs::path engine = root / "eng";
    write(engine / "build.bat", bytes("x"));
    write(engine / "engine" / "src" / "mealkit" / "x.h", bytes("x"));
    write(engine / "samples" / "demo" / "mealkit.project", bytes("name demo\n"));
    Project sample;
    CHECK(readProject(str(engine / "samples" / "demo"), sample));
    CHECK(mkcontract::sameDirectory(buildRoot(sample), str(engine)));
    CHECK(headlessExe(sample).empty());
#if defined(_WIN32)
    write(engine / "build" / "Release" / "bin" / "demo_headless.exe", bytes("x")); // an old build/<config> tree is still found
#else
    write(engine / "build" / "Release" / "bin" / "demo_headless", bytes("x"));
#endif
    CHECK(!headlessExe(sample).empty());
    const std::vector<std::string> mp = mpTestArgs(sample, 3, 900);
    CHECK(mp.size() > 6 && mp[mp.size() - 1] == "900" && mp[mp.size() - 3] == "3");
    CHECK(mp.end() != std::find_if(mp.begin(), mp.end(), [&](const std::string& a) {
              return mkcontract::sameDirectory(fs::path(a).parent_path().parent_path().string(), str(engine));
          })); // the engine's tools/mp_test.ps1
    Project plain;
    write(root / "plain" / "mealkit.project", bytes("name plain\n"));
    CHECK(readProject(str(root / "plain"), plain) && mkcontract::sameDirectory(buildRoot(plain), plain.directory));

    // Scenario list and output
    write(engine / "samples" / "demo" / "tests" / "b.scenario", bytes("tick 1 x == 1\n"));
    write(engine / "samples" / "demo" / "tests" / "a.scenario", bytes("tick 1 x == 1\n"));
    write(engine / "samples" / "demo" / "tests" / "a.rec", bytes("x"));
    const std::vector<std::string> list = listScenarios(sample);
    CHECK(list.size() == 2 && fs::path(list[0]).filename() == "a.scenario");
    ScenarioResult r = parseScenarioOutput("[ 0.1][WARN ] x\nSCENARIO ok a.scenario checks=4\n", 0);
    CHECK(r.state == ScenarioResult::State::Passed && r.checks == 4 && r.failures.empty());
    r = parseScenarioOutput("SCENARIO FAIL a.scenario:3 tick 5 x == 1 (got 2)\nSCENARIO FAIL a.scenario failed=1/4\n", 6);
    CHECK(r.state == ScenarioResult::State::Failed && r.checks == 4 && r.failed == 1 && r.failures.size() == 1);
    CHECK(r.failures.size() == 1 && r.failures[0] == "a.scenario:3 tick 5 x == 1 (got 2)");
    r = parseScenarioOutput("[ERROR] scene not found\n", 1);
    CHECK(r.state == ScenarioResult::State::Failed && r.failures.size() == 1);
    CHECK(scenarioArgs("h", "a", true).back() == "--update-expected" && scenarioArgs("h", "a", false).size() == 3);
    r = parseScenarioOutput("SCENARIO ok a.scenario checks=4\n", 139); // crashed while closing
    CHECK(r.state == ScenarioResult::State::Failed && r.failures.size() == 1 && r.failures[0].find("139") != std::string::npos);
    MpTestResult m = parseMpTestOutput("x\nPASS: 4 peers identical after 900 ticks\n", 0);
    CHECK(m.passed && m.line == "PASS: 4 peers identical after 900 ticks");
    m = parseMpTestOutput("FAIL: see build\\mp_test\n", 1);
    CHECK(!m.passed && m.line == "FAIL: see build\\mp_test");

    // Report → scenario: the recording copied next to it, inputs/ticks/scene lines, no checks (the engine's --update-expected adds them)
    const fs::path game = root / "game2";
    write(game / "bugreports" / "2026-11-02_10-00.zip",
          zip({{"info.txt", bytes("# MealKit bug report\nscene = scenes/arena.scene\nnote = stuck\ntick = 40\n")},
               {"replay.rec", recording(1, 3, 41)}}));
    write(game / "replays" / "2026-11-02_11-00.rec", recording(2, 4, 90));
    const std::vector<Entry> entries = listEntries(str(game));
    CHECK(entries.size() == 2);
    for (const Entry& e : entries) {
        Report report;
        CHECK(loadReport(e, report));
        std::string path, error;
        CHECK(writeScenarioFromReport(report, sample, path, error));
        std::string text;
        CHECK(mkcontract::readFile(path, text));
        const std::string name = std::string(kindName(e.kind)) + "_" + e.name;
        CHECK(fs::path(path).filename() == name + ".scenario");
        CHECK(text.find("inputs " + name + ".rec\n") != std::string::npos);
        CHECK(text.find("\ntick ") == std::string::npos);
        if (e.kind == Kind::Bug) CHECK(text.find("ticks 41\n") != std::string::npos && text.find("scene scenes/arena.scene\n") != std::string::npos);
        else CHECK(text.find("ticks ") == std::string::npos);
        std::vector<uint8_t> rec;
        std::ifstream in(fs::path(path).replace_extension(".rec"), std::ios::binary);
        rec.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        CHECK(readRecording(rec).valid);
        CHECK(!writeScenarioFromReport(report, sample, path, error)); // already there
    }
    Report empty;
    std::string path, error;
    CHECK(!writeScenarioFromReport(empty, sample, path, error));
}

// --file, and a build older than the code
void testFiles(const fs::path& root) {
    const fs::path p = root / "files", engine = root / "files_engine";
    write(p / "mealkit.project", bytes("name files\nengine " + str(engine) + "\n"));
    write(p / "assets" / "replays" / "a.rec", recording(1, 1, 5));
    write(p / "tests" / "b.rec", recording(1, 1, 5));
    write(p / "tests" / "c.txt", bytes("x"));
    write(root / "sent" / "crashed.zip", zip({{"crash.txt", bytes("signal = 11\n")}}));
    Project project;
    CHECK(readProject(str(p), project));
    const auto same = [](const std::string& a, const fs::path& b) { return !a.empty() && fs::equivalent(a, b); };
    CHECK(same(resolveFile(project, "replays/a.rec"), p / "assets" / "replays" / "a.rec")); // how hosts name it
    CHECK(same(resolveFile(project, "tests/b.rec"), p / "tests" / "b.rec"));
    CHECK(same(resolveFile(project, str(root / "sent" / "crashed.zip")), root / "sent" / "crashed.zip"));
    CHECK(resolveFile(project, "nothing.rec").empty() && resolveFile(project, "").empty() && resolveFile(project, "tests").empty());
    CHECK(same(projectAbove(str(p / "tests" / "b.rec")), p) && projectAbove(str(root / "sent" / "crashed.zip")).empty());
    Entry e;
    std::string error;
    CHECK(fileEntry(str(p / "tests" / "b.rec"), e, error) && e.kind == Kind::Replay && e.name == "b" && e.stamp.empty() && e.bytes > 0);
    CHECK(fileEntry(str(root / "sent" / "crashed.zip"), e, error) && e.kind == Kind::Crash);
    CHECK(!fileEntry(str(p / "tests" / "c.txt"), e, error) && !error.empty());
    CHECK(!fileEntry(str(p / "none.rec"), e, error));

    const fs::path tree = p / "build" / "linux" / "Release", exe = tree / "bin" / "files_headless";
    const fs::path source = p / "source" / "sim" / "World.cpp", kernel = engine / "engine" / "core" / "Zip.cpp";
    for (const fs::path& f : {exe, source, kernel, p / "source" / "tests" / "T.cpp", p / "source" / "notes.txt"}) write(f, bytes("x"));
    const fs::file_time_type now = fs::last_write_time(exe);
    const auto age = [&](const fs::path& f, int minutes) { fs::last_write_time(f, now - std::chrono::minutes(minutes)); };
    age(exe, 10), age(source, 20), age(kernel, 20); // the test's and the note's times say nothing
    CHECK(newerSource(project, str(exe)).empty());
    age(source, 5);
    CHECK(same(newerSource(project, str(exe)), source));
    write(tree / ".ninja_log", bytes("x")); // built since, nothing to link
    age(tree / ".ninja_log", 3);
    CHECK(newerSource(project, str(exe)).empty());
    age(kernel, 1);
    CHECK(same(newerSource(project, str(exe)), kernel));
    write(engine / "INSTALLED", bytes("x")); // nobody edits an installed engine
    CHECK(newerSource(project, str(exe)).empty());
    CHECK(newerSource(project, str(p / "nothing")).empty());
}

// Every tr()/trf()/trn() text of the app has its Korean line (mkkit/StringsTest.h)
void testTranslations() {
    setLanguage("ko");
    CHECK(mkkit::checkStrings(MKQA_SOURCE_DIR "/tool", &hasTranslation) == 0);
}

} // namespace

int main() {
    const fs::path root = fs::temp_directory_path() / "mkqa_tests";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root);
    testRecording();
    testZip(root);
    testReports(root);
    testCrashes(root);
    testJunit();
    testProject(root);
    testTests(root);
    testFiles(root);
    testTranslations();
    fs::remove_all(root, ec);
    if (g_failures) {
        std::printf("FAIL (%d)\n", g_failures);
        return 1;
    }
    std::printf("PASS\n");
    return 0;
}
