// mkqa tests: zip reading, recordings, the report list and reports, projects. Builds a fake game folder in the temp folder.
#include "../tool/Reasons.h"
#include "Strings.h"

#include <mkkit/StringsTest.h>
#include "mkqa/Balance.h"
#include "mkqa/Reports.h"
#include "mkqa/Bisect.h"
#include "mkqa/Build.h"
#include "mkqa/Coverage.h"
#include "mkqa/Health.h"
#include "mkqa/History.h"
#include "mkqa/Mute.h"
#include "mkqa/Notify.h"
#include "mkqa/ProjectCheck.h"
#include "mkqa/Tests.h"
#include "mkqa/Triage.h"
#include "mkqa/Schedule.h"

#include <mkcontract/Files.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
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

    // Into the trash with what belongs to it
#if defined(__linux__)
    setenv("XDG_DATA_HOME", str(root / "data").c_str(), 1);
    std::string error;
    if (list.size() == 4) {
        write(root / "clip.mp4", bytes("video"));
        CHECK(attachFile(list[2], str(root / "clip.mp4"), error) && attachFile(list[2], str(root / "clip.mp4"), error));
        CHECK(attachedFiles(list[2]).size() == 2 && !attachFile(list[2], str(root / "none.mp4"), error));
        CHECK(changeTriage(list[2], "dana", [](Triage& t) { t.owner = "dana"; }, error));
        CHECK(trashReport(list[2], error));
        CHECK(listEntries(str(game)).size() == 3 && attachedFiles(list[2]).empty() && !readTriage(list[2]).touched());
        const fs::path trash = root / "data" / "Trash";
        std::string info;
        CHECK(fs::exists(trash / "files" / "2026-10-28_13-53-2.zip") && fs::exists(trash / "files" / "2026-10-28_13-53-2.files" / "clip-2.mp4"));
        CHECK(mkcontract::readFile(str(trash / "info" / "2026-10-28_13-53-2.zip.trashinfo"), info) && info.find("Path=" + list[2].path + "\n") != std::string::npos);
        CHECK(!trashReport(list[2], error));
    }
#endif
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

// The call stack the engine writes since 0.9.66, and functions for it
void testStacks(const fs::path& root) {
    CHECK(plainFunction("mealkit::World::step(float, std::vector<int>&)") == "mealkit::World::step");
    CHECK(plainFunction("mealkit::(anonymous namespace)::hit(int)") == "mealkit::(anonymous namespace)::hit");
    CHECK(plainFunction("mealkit::`anonymous namespace'::hit") == "mealkit::(anonymous namespace)::hit");
    CHECK(plainFunction("game::Pool<int (*)(char)>::add(int) [clone .cold]") == "game::Pool<int (*)(char)>::add");
    CHECK(plainFunction("game::run()::{lambda(int)#1}::operator()(int) const") == "game::run::{lambda(int)#1}::operator()");
    CHECK(plainFunction("game::Id::operator<(game::Id const&) const") == "game::Id::operator<");
    CHECK(plainFunction("main") == "main");

    const std::string crash = "signal = 11\naddress = (nil)\nmodule = my game\nbuild = ab12\nstack:\nlibc.so.6+0x10\nmy game+0x1000\nmy game+0x2000\nmy game+0x2000\n?+0x5\nmy game+0x3000\nmy game+0x4000\n";
    CrashStack stack = parseStack(crash);
    CHECK(stack.module == "my game" && stack.build == "ab12" && stack.frames.size() == 7);
    CHECK(stack.frames.size() == 7 && !stack.frames[0].own && stack.frames[1].own && stack.frames[1].offset == 0x1000 && !stack.frames[4].own);
    CHECK(stackKey(stack) == "my game ab12 1000 < 2000 < 2000");
    CHECK(crashFrame(stack) == &stack.frames[1] && frameText(stack.frames[1]) == "my game+0x1000");

    // Names: two builds with other offsets are the same crash, inlined functions and the way out of an abort don't count
    const std::vector<std::vector<CodePlace>> found = parseAddr2line(
        "0x0000000000001000\ngame::Vec::at(int)\n/src/Vec.h:10\ngame::hit(game::Body&)\n/src/Hit.cpp:42 (discriminator 3)\n0x0000000000002000\n??\n??:0\n0x3000\nmain\n??:?\n", 4);
    CHECK(found.size() == 4 && found[0].size() == 2 && found[0][1].function == "game::hit" && found[0][1].line == 42 && found[0][1].file == "/src/Hit.cpp");
    CHECK(parseAddr2line("0x1\nf\n./build/linux/Export/./build/linux/Export/./sim/A.cpp:3\n", 1)[0][0].file == "sim/A.cpp");
    CHECK(found.size() == 4 && found[1].empty() && found[2].size() == 1 && found[2][0].file.empty() && found[3].empty());
    const std::vector<std::vector<CodePlace>> mac = parseAtos("game::at(int) (in Game) (Vec.h:10)\ngame::hit(int) (in Game) (Hit.cpp:42)\n\n0x100002000\n\nmain (in Game) + 12\n", 3);
    CHECK(mac.size() == 3 && mac[0].size() == 2 && mac[0][1].function == "game::hit" && mac[0][1].file == "Hit.cpp" && mac[0][1].line == 42);
    CHECK(mac.size() == 3 && mac[1].empty() && mac[2].size() == 1 && mac[2][0].function == "main" && mac[2][0].line == 0);
    const fs::path user = root / "stacks";
    const SymbolSource source{str(user / "game"), {}, str(user / "cache")};
    std::string problem;
    CHECK(!resolveStack(source, stack, problem) && problem.find("ab12") != std::string::npos);
    const auto report = [&](const char* name, const std::string& build, const std::string& text) {
        const fs::path path = user / name;
        write(path, zip({{"info.txt", bytes("# MealKit crash report\n")}, {"crash.txt", bytes(text)}, {"log.txt", bytes("[  1.0][ERROR] Assertion failed: p (Hit.cpp:9)\n")}}));
        write(user / "cache" / (build + ".txt"), bytes("10\tgame::raiseAbort\t\t0\n20\tgame::Vec::at\tVec.h\t10\n20\tgame::hit\t/src/Hit.cpp\t42\n30\tgame::step\t/src/World.cpp\t7\n40\tmain\t\t0\n"
                                                       "120\tgame::hit\t/src/Hit.cpp\t43\n130\tgame::step\t/src/World.cpp\t9\n140\tmain\t\t0\n"));
        Entry e;
        e.kind = Kind::Crash;
        e.path = str(path);
        Report r;
        CHECK(loadReport(e, r));
        resolveCrash(r, source);
        return r;
    };
    const std::string head = "module = g\nbuild = ";
    std::vector<Report> all;
    all.push_back(report("a.zip", "aa1", "signal = 11\n" + head + "aa1\nstack:\ng+0x20\ng+0x30\ng+0x40\n"));
    all.push_back(report("b.zip", "aa2", "exception = c0000005\n" + head + "aa2\nstack:\nntdll.dll+0x9\ng+0x120\ng+0x130\ng+0x130\ng+0x140\n"));
    all.push_back(report("c.zip", "aa2", "signal = 11\n" + head + "aa2\nstack:\ng+0x130\ng+0x140\n"));
    all.push_back(report("d.zip", "aa2", "exception = e0000ab0 (abort)\n" + head + "aa2\nstack:\ng+0x10\ng+0x30\ng+0x40\n"));
    CHECK(all[0].crashSite == "signal 11 at game::Vec::at (Vec.h:10)" && all[0].stackProblem.empty());
    CHECK(sameCrash(all, 0) == std::vector<size_t>({0, 1}) && sameCrash(all, 2).size() == 1);
    CHECK(all[3].crashSite == "e0000ab0 (abort) at game::step (World.cpp:7): Assertion failed: p (Hit.cpp:9)" && all[3].crashKey == "abort at game::step < main");
    CHECK(all[0].summaryText().find("(inlined)") != std::string::npos && all[0].summaryText().find("g+0x20") == std::string::npos);
    // An abort on Windows without names: only the log tells them apart
    CHECK(report("e.zip", "aa2", "exception = e0000ab0 (abort)\n" + head + "bb\nstack:\ng+0x1\ng+0x2\n").crashKey == "e0000ab0 (abort): Assertion failed: p (Hit.cpp:9)");
    // MkKit's stacks have no build: shown, not looked up
    stack = parseStack("signal = 6\nplace = MkQA+0x1a2b\n\nstack:\n/lib/libc.so.6(abort+0xd3) [0x7f01]\n/opt/MkQA(+0x1a2b) [0x5501]\n");
    CHECK(stack.frames.size() == 2 && stack.module == "MkQA" && stack.frames[0].places.size() == 1 && stack.frames[1].own && stack.frames[1].offset == 0x1a2b);
    CHECK(findSymbols(source, "../x", "aa1").empty());
}

void testTriage(const fs::path& root) {
    const fs::path dir = root / "triage";
    const auto entry = [&](const char* name, const char* version, const char* key, std::vector<Report>& all, std::vector<Triage>& triage) {
        Report r;
        r.entry.path = str(dir / (std::string(name) + ".zip"));
        r.entry.name = name;
        r.entry.kind = Kind::Crash;
        r.crashKey = key;
        r.info.emplace_back("gameVersion", version);
        write(dir / (std::string(name) + ".zip"), bytes("x"));
        triage.push_back(readTriage(r.entry));
        all.push_back(std::move(r));
    };
    CHECK(compareVersions("0.9.10", "0.9.9") > 0 && compareVersions("1.0", "1.0.0") == 0 && compareVersions("0.9", "1") < 0);
    std::vector<Report> all;
    std::vector<Triage> triage;
    entry("c", "0.3.0", "k", all, triage), entry("b", "0.2.0", "k", all, triage), entry("a", "0.1.0", "k", all, triage), entry("z", "0.1.0", "", all, triage);
    std::string error;
    CHECK(groupTriage(all, triage, 1).from == 1 && !groupTriage(all, triage, 1).cameBack);
    write(dir / "a.qa.txt", bytes("priority high\nstatus open\n")); // written by hand, with a line of a newer version
    CHECK(changeTriage(all[2].entry, "dana", [](Triage& t) { t.status = Status::Fixed, t.fixedIn = "0.2.5", t.note = "two\nlines \\n"; }, error));
    triage[2] = readTriage(all[2].entry);
    CHECK(triage[2].status == Status::Fixed && triage[2].note == "two\nlines \\n" && triage[2].others.size() == 1 && triage[2].changed.find("dana") != std::string::npos);
    CHECK(groupTriage(all, triage, 0).from == 2 && groupTriage(all, triage, 0).cameBack);
    all[0].info[0].second = "0.2.4"; // an old build that somebody still plays
    CHECK(!groupTriage(all, triage, 0).cameBack);
    CHECK(groupTriage(all, triage, 3).from == 3);

    // The shared folder
    const fs::path shared = dir / "shared";
    write(dir / "game" / "crash" / "2026-12-01_10-00.zip", zip({{"crash.txt", bytes("signal = 11\n")}}));
    const std::vector<Entry> own = listEntries(str(dir / "game"));
    CHECK(own.size() == 1 && !shareReport(own[0], str(shared), "me@pc", error)); // no such folder: not made somewhere by a typing mistake
    fs::create_directories(shared);
    CHECK(own.size() == 1 && changeTriage(own[0], "me", [](Triage& t) { t.owner = "lee"; }, error) && shareReport(own[0], str(shared), "me@pc", error));
    write(shared / "ann@b" / "bugreports" / "2026-12-02_10-00.zip", zip({{"info.txt", bytes("note = x\n")}}));
    write(shared / "2026-12-03_10-00.zip", zip({{"crash.txt", bytes("signal = 6\n")}}));
    const std::vector<Entry> merged = mergeEntries(own, listShared(str(shared)), "me@pc");
    CHECK(merged.size() == 3);
    if (merged.size() == 3) {
        CHECK(merged[0].from == "?" && merged[1].from == "ann@b" && merged[2].from == "me@pc" && readTriage(merged[2]).owner == "lee");
        Report r;
        CHECK(loadReport(merged[0], r) && r.entry.kind == Kind::Crash);
    }

    // Issues
    CHECK(githubRepository("git@github.com:a/b.git") == "a/b" && githubRepository("https://github.com/a/b") == "a/b" && githubRepository("https://gitlab.com/a/b").empty());
    CHECK(issueUrl("a/b", "#12") == "https://github.com/a/b/issues/12" && issueUrl("", "12").empty() && issueUrl("a/b", "soon").empty() && issueUrl("", "https://x/1") == "https://x/1");
    Report r;
    r.entry.kind = Kind::Bug;
    r.entry.path = "/home/dana/x.zip";
    r.info = {{"note", "falls & dies"}, {"cpu", "a|b"}};
    CHECK(issueTitle(r) == "falls & dies" && issueBody(r).find("a\\|b") != std::string::npos && issueBody(r).find("dana") == std::string::npos);
    CHECK(newIssueUrl("a/b", "x & y", "1\n2") == "https://github.com/a/b/issues/new?title=x%20%26%20y&body=1%0A2");
    CHECK(newIssueUrl("a/b", "t", std::string(20000, '"')).size() <= 7500);

    // Settings
    const fs::path project = dir / "project";
    write(project / "mealkit.project", bytes("name Game\n"));
    write(project / ".git" / "config", bytes("[core]\n\tbare = false\n[remote \"origin\"]\n\turl = https://github.com/me/game.git\n"));
    Project p;
    CHECK(readProject(str(project), p) && readQaSettings(p).github == "me/game" && readQaSettings(p).sharedReports.empty());
    CHECK(setSharedReports(p, str(shared)) && readQaSettings(p).sharedReports == str(shared));
    write(project / "qa" / "settings.txt", bytes("github x/y\nresults ../res\nsymbols /a\nsymbols b\nsuite nightly smoke slow\n"));
    const QaSettings s = readQaSettings(p);
    CHECK(s.github == "x/y" && s.results == str(dir / "res") && s.symbols.size() == 2 && s.symbols[1] == str(project / "b"));
    CHECK(s.suites.size() == 1 && s.suites[0].name == "nightly" && s.suites[0].tags.size() == 2);
}

void testScenarios(const fs::path& root) {
    const std::string text = "# The bot falls\r\n# twice\r\nseed 7\r\n\r\ntick 10 slots[0].falls == 0\r\n# in between\r\ntick 2.5s  parts[0].flow.phase   ==  Playing now\r\n";
    ScenarioDoc d = ScenarioDoc::parse(text);
    CHECK(d.text() == text && d.value("seed") == "7" && d.value("scene").empty() && d.checks().size() == 2 && d.problems().empty());
    CHECK(d.checks()[1].check.when == "2.5s" && d.checks()[1].check.value == "Playing now");
    d.setTags({"smoke", "net"});
    d.setValue("ticks", "300");
    d.setParam("seed", {"1", "2"});
    d.setCheck(d.checks()[0].line, {"20", "slots[0].falls", "<", "3"});
    d.addCheck({"30", "tick", "==", "31"});
    CHECK(d.text().rfind("# The bot falls\r\n# twice\r\n", 0) == 0 && d.text().find("tick 20 slots[0].falls < 3\r\n# in between\r\n") != std::string::npos);
    CHECK(d.tags().size() == 2 && d.params().size() == 1 && d.value("ticks") == "300" && d.checks().size() == 3 && d.problems().empty());
    d.setTags({}), d.setParam("seed", {}), d.setValue("ticks", ""), d.removeLine(d.checks()[2].line);
    d.setCheck(d.checks()[0].line, {"10", "slots[0].falls", "==", "0"});
    CHECK(d.text() == text);
    CHECK(ScenarioDoc::parse("speed 3\nseed x\ntick 1 a = 2\n#@ param speed 1\ntick -1 a == 2\ntick 1 a ==\n").problems().size() == 6);
    CHECK(!checkProblem({"1.5", "a", "==", "1"}).empty() && checkProblem({"1.5s", "a", "==", "1"}).empty());

    const fs::path dir = root / "scenarios";
    write(dir / "tests" / "a.scenario", bytes("#@ tags smoke\n#@ param seed 1 2 3\n#@ param inputs x.rec y.rec\ninputs x.rec\ntick 1 a == 1\n"));
    write(dir / "tests" / "b.scenario", bytes("seed 1\ntick 1 a == 1\n"));
    const std::vector<TestItem> items = testItems({str(dir / "tests" / "a.scenario"), str(dir / "tests" / "b.scenario")});
    CHECK(items.size() == 7 && items[6].id == "b" && items[1].id == "a [seed 1, inputs y.rec]");
    CHECK(tagsMatch({"smoke"}, {}) && tagsMatch({"smoke"}, {"net", "smoke"}) && !tagsMatch({"smoke", "slow"}, {"smoke", "-slow"}) && tagsMatch({}, {"-slow"}) && !tagsMatch({}, {"smoke"}));
    std::string error, variant;
    CHECK(scenarioToRun(items[6], str(dir / "work"), error) == items[6].file);
    const std::string ran = scenarioToRun(items[1], str(dir / "work" / "v"), error);
    CHECK(mkcontract::readFile(ran, variant));
    CHECK(variant == "#@ tags smoke\n#@ param seed 1 2 3\n#@ param inputs x.rec y.rec\ninputs ../../tests/y.rec\ntick 1 a == 1\nseed 1\n"); // the check keeps its line

    // What --write finds
    Project q;
    write(dir / "mealkit.project", bytes("name Game\ntickRate 60\n"));
    write(dir / "tests" / "x.rec", bytes("r"));
    write(dir / "assets" / "scenes" / "one.scene", bytes("\n"));
    CHECK(readProject(str(dir), q));
    const auto found = [&](const char* scenario, const char* file = "new.scenario") {
        std::string all;
        for (const mkcontract::Finding& f : writeFindings(q, file, scenario)) all += (f.error ? "E" : "W") + std::to_string(f.line) + " " + f.text + "\n";
        return all;
    };
    CHECK(found("scene scenes/one.scene\ninputs x.rec\nticks 300\ntick 299 a == 1\ntick 4.9s a == 1\n").empty());
    CHECK(found("ticks 300\ntick 300 a == 1\ntick 5s a == 1\n").rfind("W2 never reached", 0) == 0 && found("ticks 300\ntick 5s a == 1\n").rfind("W2 ", 0) == 0);
    CHECK(found("seed 1\n").rfind("E0 no \"tick", 0) == 0 && found("speed 2\ntick 1 a == 1\n") == "E1 unknown key speed\n");
    CHECK(found("inputs y.rec\ntick 1 a == 1\n") == "E0 no recording tests/y.rec\n" && found("#@ param inputs x.rec z.rec\ntick 1 a == 1\n") == "E0 no recording tests/z.rec\n");
    CHECK(found("scene scenes/two.scene\ntick 1 a == 1\n") == "W0 no scene scenes/two.scene in the assets\n" && found("tick 1 a == 1\n", "sub/a.scenario").rfind("E0 only", 0) == 0);

    const auto fields = parseFields("Build: x\nQUERY {\"tick\":3,\"state\":{\"tick\":\"4\",\"name\":\"a \\\"b\\\"\",\"slots[0].falls\":\"0\"},\"tuning\":{\"x\":\"1\"}}\n");
    CHECK(fields.size() == 3 && fields[1].second == "a \"b\"" && fields[2].first == "slots[0].falls" && parseFields("nothing").empty());

    // Checklists
    Project p;
    write(dir / "mealkit.project", bytes("name Game\n"));
    CHECK(readProject(str(dir), p) && readChecklists(p).empty());
    std::string path;
    CHECK(writeNewChecklist(p, "Before a release", path, error) && !writeNewChecklist(p, "Before a release", path, error));
    const std::vector<Checklist> lists = readChecklists(p);
    CHECK(lists.size() == 1 && lists[0].title == "Before a release" && lists[0].items.size() == 2 && lists[0].items[0].section == "Start");
    if (lists.empty()) return;
    const std::string item = lists[0].items[0].text;
    CHECK(addCheckRecord(lists[0], {"2026-01-02 10:00", "0.2 b", "ann", "fail", item, "black\tscreen"}, error));
    CHECK(addCheckRecord(lists[0], {"2026-01-01 10:00", "0.1 a", "lee", "pass", item, ""}, error));
    const std::vector<CheckRecord> records = readCheckRecords(lists[0]);
    CHECK(records.size() == 2 && lastRecord(records, item, "") && lastRecord(records, item, "")->note == "black screen");
    CHECK(lastRecord(records, item, "0.1 a") && lastRecord(records, item, "0.1 a")->who == "lee" && !lastRecord(records, item, "0.3"));
}

void testRunner([[maybe_unused]] const fs::path& root) {
    CHECK(firstDifference("0 a\n1 b\n2 c\n", "0 a\n1 b\n") == -1 && firstDifference("0 a\n1 b\n", "0 a\n1 c\n") == 1 && firstDifference("", "0 a\n") == -1);
    const std::vector<uint8_t> rec = randomRecording({5, 2, 100, ""});
    const Recording header = readRecording(rec);
    CHECK(header.valid && header.players == 2 && header.ticks == 100 && header.seed == 5);
    CHECK(rec == randomRecording({5, 2, 100, ""}) && rec != randomRecording({6, 2, 100, ""}));
    const std::vector<MpCase> matrix = mpMatrix(600, {1, 3}, {0, 80}, {}, {0.0, 2.5});
    CHECK(matrix.size() == 8 && mpCaseName(matrix[0]) == "mp_test [clients 1, ticks 600]" && mpCaseName(matrix[7]) == "mp_test [ticks 600, lag 80, loss 2.5]");
    CHECK(mpCaseName({}) == "mp_test" && mpTestTimeout({3, 900, 100, 0, 0}) > mpTestTimeout({}));
#if !defined(_WIN32)
    // A game made of a script: what the scenario's name asks for
    const fs::path dir = root / "runner";
    write(dir / "mealkit.project", bytes("name Game\n"));
    write(dir / "build.bat", bytes(""));
    write(dir / "game", bytes("#!/bin/sh\n"
                              "while [ $# -gt 0 ]; do case \"$1\" in --test) t=\"$2\"; shift;; --hash-log) h=\"$2\"; shift;; esac; shift; done\n"
                              "echo \"Build: version 0.1.0, commit abc, simulation 73c907401a03a143, clang-x64\"\n"
                              "n=$(cat \"$t.count\" 2>/dev/null || echo 0); n=$((n+1)); echo $n > \"$t.count\"\n"
                              "[ -n \"$h\" ] && echo \"0 aa\" > \"$h\"\n"
                              "case \"$t\" in\n"
                              "*bad*) echo \"SCENARIO FAIL $t:3 tick 1 a == 1 (got 2)\"; echo \"SCENARIO FAIL $t failed=1/2\"; exit 6;;\n"
                              "*flaky*) [ $n = 1 ] && exit 3;;\n"
                              "*differs*) echo \"1 $n\" >> \"$h\";;\n"
                              "*slow*) sleep 20;;\n"
                              "esac\n"
                              "echo \"SCENARIO ok $t checks=2\"\n"));
    fs::permissions(dir / "game", fs::perms::owner_all);
    for (const char* name : {"good", "bad", "flaky", "differs"}) write(dir / "tests" / (std::string(name) + ".scenario"), bytes("seed 1\ntick 1 a == 1\n"));
    write(dir / "tests" / "variant_bad.scenario", bytes("#@ param seed 4 5\nseed 1\ntick 1 a == 1\n"));
    Project p;
    CHECK(readProject(str(dir), p));
    std::vector<RunTask> tasks;
    std::string error;
    for (const TestItem& item : testItems(listScenarios(p))) CHECK(scenarioTask(p, str(dir / "game"), item, {.retries = 2}, tasks.emplace_back(), error));
    CHECK(tasks.size() == 6);
    std::map<std::string, TestResult> results;
    {
        Runner runner;
        runner.add(tasks, 3);
        runner.wait();
        for (TestResult& r : runner.take()) results[r.id] = r;
        CHECK(runner.left() == 0);
    }
    CHECK(results["good"].state == TestState::Passed && results["good"].runs == 1 && results["good"].checks == 2 && results["good"].build.rfind("version 0.1.0", 0) == 0);
    CHECK(results["bad"].state == TestState::Failed && results["bad"].runs == 3 && results["bad"].failures.size() == 1);
    CHECK(results["flaky"].state == TestState::Flaky && results["flaky"].failedRuns == 1 && results["flaky"].failures.size() == 1);
    CHECK(testCase(results["flaky"]).passed && junitXml("g", {testCase(results["flaky"])}).find("<flakyFailure") != std::string::npos);
    CHECK(results["variant_bad [seed 4]"].state == TestState::Failed);
    if (!results["variant_bad [seed 4]"].failures.empty()) CHECK(results["variant_bad [seed 4]"].failures[0].rfind(str(dir / "tests" / "variant_bad.scenario") + ":3", 0) == 0);
    const auto run = [&](const char* name, const RunSettings& settings) {
        RunTask t;
        CHECK(scenarioTask(p, str(dir / "game"), testItems({str(dir / "tests" / (std::string(name) + ".scenario"))})[0], settings, t, error));
        return runTask(t, {});
    };
    CHECK(run("differs", {.repeat = 3}).state == TestState::Failed && run("differs", {}).state == TestState::Passed);
    fs::remove(dir / "tests" / "flaky.scenario.count");
    const TestResult repeated = run("flaky", {.repeat = 4});
    CHECK(repeated.state == TestState::Failed && repeated.runs == 4 && repeated.failedRuns == 1);
    CHECK(run("good", {.soakSeconds = 0.3}).runs > 1);
    write(dir / "tests" / "slow.scenario", bytes("tick 1 a == 1\n"));
    const TestResult late = run("slow", {.timeoutSeconds = 1});
    CHECK(late.state == TestState::Failed && !late.failures.empty() && late.failures[0] == timeoutMessage(1));
    {
        Runner runner;
        RunTask t;
        scenarioTask(p, str(dir / "game"), testItems({str(dir / "tests" / "slow.scenario")})[0], {}, t, error);
        runner.add({t, t}, 1);
        runner.stop();
        runner.wait();
        std::vector<TestResult> news = runner.take();
        CHECK(!news.empty() && news.back().state == TestState::NotRun);
        t = {};
        scenarioTask(p, str(dir / "game"), testItems({str(dir / "tests" / "good.scenario")})[0], {}, t, error);
        runner.add({t}, 1); // goes on after a stop
        runner.wait();
        news = runner.take();
        CHECK(!news.empty() && news.back().state == TestState::Passed);
    }
    RunTask random;
    CHECK(randomTask(p, str(dir / "game"), {.seed = 3, .ticks = 60, .scene = ""}, {}, random, error) && fs::exists(random.file));
    CHECK(runTask(random, {}).state == TestState::Passed && !fs::exists(random.file));
    CHECK(fs::is_empty(dir / "build" / "mkqa" / "hashes"));
#endif
}

void testHistory(const fs::path& root) {
    const std::string folder = str(root / "history");
    const auto result = [](const char* id, TestState state, double seconds, const char* message = "") {
        TestResult r;
        r.id = id, r.state = state, r.seconds = seconds, r.runs = 1, r.failedRuns = state != TestState::Passed;
        if (*message) r.failures = {message};
        return r;
    };
    const auto keep = [&](const char* version, const char* date, const std::vector<TestResult>& results, const char* system = "clang-x64") {
        BuildRecord b = buildOf(std::string("version ") + version + ", commit c6ea04d, simulation 73c907401a03a143, " + system, "");
        CHECK(b.version == version && b.commit == "c6ea04d" && b.id == "73c907401a03" && b.system == system);
        b.first = date;
        std::string error;
        CHECK(keepResults(folder, b, results, 0, error));
    };
    using S = TestState;
    CHECK(readResults(folder).empty() && htmlReport("Game", {}).find("No test results") != std::string::npos);
    keep("0.1", "2026-01-01 10:00", {result("a", S::Passed, 1), result("b [seed 1]", S::Failed, 1, "x\ty\nz"), result("c", S::Passed, 1), result("never", S::NotRun, 0)});
    keep("0.1", "2026-01-01 10:00", {result("a", S::Passed, 2)}); // the same build again
    keep("0.2", "2026-01-02 10:00", {result("a", S::Passed, 1), result("b [seed 1]", S::Passed, 1)});
    keep("0.2", "2026-01-02 10:00", {result("a", S::Failed, 1)}, "msvc-x64"); // another system
    keep("0.10", "2026-01-03 10:00", {result("a", S::Failed, 1, "tick 1 <a> == 1"), result("b [seed 1]", S::Passed, 9), result("c", S::Flaky, 1, "once"), result("d", S::Passed, 1)});
    const std::vector<BuildRecord> builds = readResults(folder);
    CHECK(builds.size() == 4 && builds[0].version == "0.1" && builds.back().version == "0.10");
    if (builds.size() != 4) return;
    const TestRecord* a = builds[0].find("a");
    CHECK(a && a->runs == 2 && a->seconds == 2.0 && a->date.size() == 16 && !builds[0].find("never"));
    CHECK(builds[0].find("b [seed 1]") && builds[0].find("b [seed 1]")->message == "x y" && builds[0].find("b [seed 1]")->state == S::Failed);
    const std::vector<TestChange> changes = compareBuilds(builds, 3);
    CHECK(changes.size() == 4);
    if (changes.size() == 4) {
        CHECK(changes[0].id == "a" && changes[0].kind == TestChange::Kind::Broke && changes[0].since == builds[1].label() + "" );
        CHECK(changes[1].id == "c" && changes[1].kind == TestChange::Kind::Flaky && changes[2].kind == TestChange::Kind::New);
        CHECK(changes[3].id == "b [seed 1]" && changes[3].slower() && changes[3].before == 1.0);
    }
    const std::string page = htmlReport("Game <1>", builds);
    CHECK(page.find("Game &lt;1&gt;") != std::string::npos && page.find("tick 1 &lt;a&gt; == 1") != std::string::npos && page.find("msvc-x64") != std::string::npos);
    std::string error;
    TestResult withFile = result("e", S::Failed, 1, "/pc/tests/e.scenario:6 tick 1 a == 1 (got 0)");
    withFile.file = "/pc/tests/e.scenario";
    CHECK(keepResults(folder, builds[3], {withFile, result("random [seed 1]", S::Passed, 1), result("random [seed 2]", S::Failed, 1, "crash"), result("random [seed 3]", S::Passed, 1)}, 0, error));
    CHECK(keepResults(folder, builds[3], {result("random [seed 4]", S::Passed, 1)}, 0, error));
    const BuildRecord last = readResults(folder).back();
    CHECK(last.find("e") && last.find("e")->message == "line 6 tick 1 a == 1 (got 0)");
    CHECK(last.find("random input") && last.find("random input")->state == S::Failed && last.find("random input")->runs == 4 && last.find("random input")->message == "random [seed 2]: crash");
    CHECK(keepResults(folder, builds[3], {result("a", S::Passed, 1)}, 2, error) && readResults(folder).size() == 2);
}

void testDesync(const fs::path& root) {
    const fs::path game = root / "desynced", project = root / "desyncproject";
    const auto dump = [](int player, const char* hash, const char* falls, const char* position) {
        return bytes("# written on a desync\n@format desync 1\nplayer " + std::to_string(player) + "\ntick 900\nseed 2a\ncontent abcd\n\n[hashes]\n810 aa\n812 " + hash + "\n815 " + hash + "\n\n[state]\nmatch.time = 3\nslots[1].falls = " + falls +
                     "\n\n[bodies]\nbody 3 00000003 p " + position + " q 0 0 0 1\ncharacter 3 p 5 5 5\n");
    };
    write(game / "desync" / "desync_2a_t900_p0.txt", dump(0, "bb", "1", "1 2 3"));
    write(project / "build" / "desync" / "desync_2a_t900_p1.txt", dump(1, "cc", "2", "1 2 4"));
    write(game / "desync" / "desync_2a_t900_p10.txt", dump(10, "bb", "1", "1 2 3"));
    write(game / "desync" / "notes.txt", bytes("x"));
    write(game / "replays" / "2026-01-01_10-00.rec", recording(3, 0x2a, 850));
    write(game / "replays" / "2026-01-02_10-00.rec", recording(3, 0x2a, 300)); // ended before it
    write(game / "replays" / "2026-01-03_10-00.rec", recording(3, 7, 2000));
    const std::vector<Entry> entries = listEntries(str(game), str(project));
    CHECK(entries.size() == 4 && entries[0].kind == Kind::Desync); // the newest: its files are from now
    if (entries.size() != 4) return;
    CHECK(entries[0].name == "desync_2a_t900" && entries[0].parts.size() == 3 && entries[0].stamp.size() == 16);
    std::vector<Report> reports;
    for (const Entry& e : entries) CHECK(loadReport(e, reports.emplace_back()));
    const Report& r = reports[0];
    CHECK(r.dumps.size() == 3 && r.dumps[2].player == 10 && r.desync.tick == 812 && r.desync.odd == std::vector<uint32_t>{1});
    CHECK(r.desync.state.size() == 1 && r.desync.state[0].path == "slots[1].falls" && r.desync.state[0].values == std::vector<std::string>({"1", "2", "1"}));
    CHECK(r.desync.physics.size() == 1 && r.desync.physics[0].path == "body 3 position");
    CHECK(r.desyncSite == "slots[1].falls at tick 812" && r.value("tick") == "812" && issueTitle(r) == "Desync: slots[1].falls at tick 812");
    CHECK(issueBody(r).find("body 3 position") != std::string::npos && r.summaryText().find("differs from the others: player 1") != std::string::npos);
    const size_t match = recordingOf(reports, r);
    CHECK(match != std::string::npos && reports[match].entry.name == "2026-01-01_10-00");

    // One PC has one player's dump, another the other's: together in the shared folder
    std::string error;
    const fs::path shared = root / "desyncshared";
    fs::create_directories(shared);
    Entry mine = entries[0], other = entries[0];
    mine.parts = {entries[0].parts[0]}, other.parts = {entries[0].parts[1]}, other.path = other.parts[0];
    CHECK(shareReport(mine, str(shared), "a@1", error) && shareReport(other, str(shared), "b@2", error));
    const std::vector<Entry> together = mergeEntries({mine}, listShared(str(shared)), "a@1");
    CHECK(together.size() == 1 && together[0].parts.size() == 2 && together[0].from != "");
    Entry file;
    CHECK(fileEntry(str(game / "desync" / "desync_2a_t900_p10.txt"), file, error) && file.kind == Kind::Desync && file.parts.size() == 2);

    // Alone it doesn't say what differs
    write(root / "alone" / "desync" / "desync_1_t5_p0.txt", dump(0, "bb", "1", "1 2 3"));
    Report alone;
    CHECK(loadReport(listEntries(str(root / "alone"))[0], alone) && alone.desync.tick == -1 && alone.desyncSite == "desync at tick 900");
    write(root / "alone" / "desync" / "desync_1_t5_p0.txt", bytes("something else"));
    CHECK(!loadReport(listEntries(str(root / "alone"))[0], alone) && !alone.error.empty());

    Project p;
    p.directory = str(project), p.engine = str(root / "desyncengine");
    CHECK(!opensAtTick(p));
    write(root / "desyncengine" / "VERSION", bytes("0.9.74\n"));
    CHECK(!opensAtTick(p));
    write(root / "desyncengine" / "VERSION", bytes("0.10.0\n"));
    CHECK(opensAtTick(p));
    CHECK(editorReplayArgs("ed", p, "a.rec", 812).back() == "812" && editorReplayArgs("ed", p, "a.rec").back() == "a.rec");
}

void testPerformance(const fs::path& root) {
    std::vector<std::string> problems;
    const std::string text = "@format qa-performance 1\nrun arena scene scenes/a.scene seconds 5 runs 2\nrun menu quality 0\nbudget frame 16.6\nbudget arena memory 800\nslower menu 0\nbudget arena speed 3\nrun arena\n";
    const std::vector<PerfTest> tests = parsePerfTests(text, &problems);
    CHECK(tests.size() == 2 && problems.size() == 2);
    if (tests.size() != 2) return;
    CHECK(tests[0].runs == 2 && tests[0].seconds == 5.0 && tests[0].slower == 20.0 && tests[1].slower == 0.0 && tests[1].quality == 0);
    CHECK(perfValue(tests[0].budgets, "memory") && *perfValue(tests[0].budgets, "memory") == 800.0 && *perfValue(tests[1].budgets, "frame") == 16.6 && !perfValue(tests[1].budgets, "memory"));
    CHECK(tests[0].settings() != tests[1].settings());
    const std::vector<PerfTest> changed = parsePerfTests(withBudget(text, "arena", "memory", "900"));
    CHECK(*perfValue(changed[0].budgets, "memory") == 900.0);
    CHECK(!perfValue(parsePerfTests(withBudget(text, "arena", "memory", ""))[0].budgets, "memory"));
    CHECK(*perfValue(parsePerfTests(withBudget(text, "menu", "load", "5000"))[1].budgets, "load") == 5000.0);
    CHECK(parsePerfTests(withPerfRun("", "first")).size() == 1);

    PerfRun run;
    CHECK(parsePerfRun("x\nBENCHMARK frames=600 avg=8.25 p99=9.5 worst=12 sim=1.5 gpu=0 mem=512 gpumem=300 load=4260ms\nmore\n", "gpu         Card | driver 1 | Vulkan | 8 GB\ncpu         Chip\n", run));
    CHECK(run.pc.find("Card") == 0 && run.pc.find("Chip") != std::string::npos && perfValue(run.values, "load") && *perfValue(run.values, "load") == 4260.0 && !perfValue(run.values, "gpu"));
    CHECK(!parsePerfRun("nothing", "", run));
    CHECK(*perfValue(middleValues({{{"frame", 9.0}}, {{"frame", 30.0}}, {{"frame", 8.0}}}), "frame") == 9.0);
    const std::vector<PerfValues> before = {{{"frame", 8.0}, {"tick", 0.05}, {"worst", 10.0}}};
    CHECK(perfProblems(tests[0], {{"frame", 9.0}, {"tick", 0.1}, {"worst", 40.0}, {"memory", 100.0}}, before).empty()); // noise
    CHECK(perfProblems(tests[0], {{"frame", 10.0}, {"memory", 100.0}}, before).size() == 1);
    CHECK(perfProblems(tests[0], {{"frame", 20.0}, {"memory", 900.0}}, before).size() == 3);
    CHECK(perfProblems(tests[1], {{"frame", 12.0}}, before).empty());

    // Kept with the builds, and compared with the same PC and settings only
    const std::string folder = str(root / "perf");
    std::string error;
    const auto keep = [&](const char* version, double frame, TestState state, const char* pc = "PC") {
        BuildRecord b = buildOf(std::string("version ") + version + ", commit c6ea04d, simulation 73c907401a03a143, clang-x64", "");
        b.id = version, b.first = std::string("2026-01-0") + version[2] + " 10:00";
        TestResult r;
        r.id = "performance arena", r.state = state, r.runs = 1, r.perf.pc = pc, r.perfSettings = "s", r.perf.values = {{"frame", frame}, {"memory", 500.0}};
        if (state == TestState::Failed) r.failures = {"Frame time 20 ms, usually 8 ms (150% more)"};
        CHECK(keepResults(folder, b, {r}, 0, error));
    };
    keep("0.1", 8.0, TestState::Passed), keep("0.1", 80.0, TestState::Passed, "Other"), keep("0.2", 9.0, TestState::Passed), keep("0.3", 20.0, TestState::Failed);
    std::vector<BuildRecord> builds = readResults(folder);
    CHECK(builds.size() == 3 && builds[0].perf.size() == 2);
    const auto usual = [&](const char* now) { return perfBefore(builds, now, "performance arena", "PC", "s"); };
    CHECK(usual("0.4").size() == 2 && *perfValue(usual("0.4")[0], "frame") == 9.0 && usual("0.2").size() == 1 && perfBefore(builds, "0.4", "performance arena", "PC", "t").empty());
    CHECK(acceptPerf(folder, "performance arena", error));
    builds = readResults(folder);
    CHECK(usual("0.4").size() == 1 && *perfValue(usual("0.4")[0], "frame") == 20.0 && builds[2].find("performance arena")->state == TestState::Passed);
    CHECK(!acceptPerf(folder, "performance none", error));
    const std::string page = htmlReport("Game", builds);
    CHECK(page.find("<svg") != std::string::npos && page.find("Frame time") != std::string::npos);
    CHECK(page.find("Part of the game") == std::string::npos && builds[2].perf[0].blamed.empty()); // results without hitch systems, as older ones are

    // Where the hitches went is kept with the numbers
    BuildRecord b = buildOf("version 0.4, commit c6ea04d, simulation 73c907401a03a143, clang-x64", "");
    b.id = "0.4", b.first = "2026-01-04 10:00";
    TestResult r;
    r.id = "performance arena", r.state = TestState::Passed, r.runs = 1, r.perf.pc = "PC", r.perfSettings = "s", r.perf.values = {{"frame", 8.0}, {"hitches", 3.0}};
    r.perf.blamed = {{"enemy brain|paths", 2, 31.5f, 0.25f, 48.0f, 3.25f}, {"", 1, 20.0f, 1.0f, 30.0f, 5.0f}};
    CHECK(keepResults(folder, b, {r}, 0, error));
    builds = readResults(folder);
    const std::vector<HitchSystem>& back = builds.back().perf.at(0).blamed;
    CHECK(back.size() == 2 && back[0].name == "enemy brain paths" && back[0].count == 2 && back[0].ms == 31.5f && back[0].usual == 0.25f && back[0].frame == 48.0f && back[0].at == 3.25f && back[1].name.empty() && back[1].count == 1);
    CHECK(*perfValue(builds.back().perf[0].values, "hitches") == 3.0);
    const std::string with = htmlReport("Game", builds);
    CHECK(with.find("enemy brain paths") != std::string::npos && with.find("outside the timed parts") != std::string::npos);
}

void testPictures(const fs::path& root) {
    const fs::path dir = root / "pictures";
    write(dir / "mealkit.project", bytes("name Shots\n"));
    write(dir / "build.bat", bytes(""));
    write(dir / "tests" / "golden" / "shots.txt", bytes("@format golden 1\nroom scenes/a.scene 1 2 3 0 0 pbr\ngame start tick 2.5s seed 4 size 320x200\ngame menu frame 30\ntolerance 10 1\ntolerance menu 0 0\nignore menu 0 0 4 4\n"
                                                        "game bad\ngame menu frame 2\nignore none 1 2 3 4\n"));
    Project p;
    CHECK(readProject(str(dir), p));
    std::vector<std::string> problems;
    const std::vector<Shot> shots = readShots(p, &problems);
    CHECK(shots.size() == 3 && problems.size() == 3);
    if (shots.size() != 3) return;
    CHECK(!shots[0].game && shots[0].tolerance.difference == 10 && shots[1].when == "2.5s" && shots[1].seed == 4 && shots[1].width == 320 && shots[2].frame == 30 && shots[2].tolerance.difference == 0 && shots[2].ignored.size() == 1);

    Picture a{40, 20, std::vector<uint8_t>(40 * 20 * 4, 100)};
    Picture b = a;
    std::string error;
    CHECK(comparePictures(a, b, {}, {}).same);
    for (int x = 10; x < 20; ++x) b.rgba[static_cast<size_t>(5 * 40 + x) * 4] = 200;
    const PictureDiff d = comparePictures(a, b, {8, 0.5}, {});
    CHECK(!d.same && d.largest == 100 && d.where.x == 10 && d.where.y == 5 && d.where.width == 10 && d.where.height == 1 && d.marked.width == 40 && d.percent == 1.25);
    CHECK(comparePictures(a, b, {8, 2.0}, {}).same && comparePictures(a, b, {100, 0.0}, {}).same && comparePictures(a, b, {0, 0.0}, {{8, 4, 14, 3}}).same);
    CHECK(!comparePictures(a, Picture{20, 20, std::vector<uint8_t>(1600, 100)}, {255, 100.0}, {}).same);
    CHECK(savePicture(str(dir / "a.png"), a, error) && savePicture(str(dir / "b.png"), b, error));
    Picture back;
    CHECK(loadPicture(str(dir / "b.png"), back, error) && back.width == 40 && back.rgba == b.rgba);
    CHECK(!loadPicture(str(dir / "mealkit.project"), back, error));

    const std::vector<TestItem> items = projectTests(p);
    CHECK(std::count_if(items.begin(), items.end(), [](const TestItem& i) { return i.kind == TestKind::Picture; }) >= 3);
    CHECK(!approvePicture(p, "picture menu", "menu", error));
#if !defined(_WIN32)
    // A game that copies a picture to where it should draw one
    const char* system =
#if defined(__APPLE__)
        "macos";
#else
        "linux";
#endif
    write(dir / "qa" / "performance.txt", bytes("run arena runs 2\nbudget frame 5\n"));
    for (const char* name : {"Shots", "Shots_headless"}) {
        const fs::path exe = dir / "build" / system / "Release" / "bin" / name;
        write(exe, bytes("#!/bin/sh\ncd \"$(dirname \"$0\")/../../../..\"\n[ \"$1\" = --benchmark ] && echo 'BENCHMARK frames=10 avg=8 p99=9' && exit 0\n"
                         "for a in \"$@\"; do [ \"$last\" = --capture ] && cp next.png \"$a\"; last=\"$a\"; done\nexit 0\n"));
        fs::permissions(exe, fs::perms::owner_all);
    }
    const auto run = [&](const char* id) {
        TestResult r;
        for (const TestItem& i : projectTests(p))
            if (RunTask t; i.id == id && itemTask(p, i, {}, {}, t, error)) r = runTask(t, {});
        return r;
    };
    fs::copy_file(dir / "a.png", dir / "next.png");
    const TestResult first = run("picture menu");
    CHECK(first.state == TestState::Failed && !first.failures.empty() && first.failures[0].find("no approved picture") != std::string::npos);
    CHECK(approvePicture(p, "picture menu", "menu", error) && fs::exists(dir / "tests" / "golden" / "menu.png"));
    CHECK(run("picture menu").state == TestState::Passed);
    fs::copy_file(dir / "b.png", dir / "next.png", fs::copy_options::overwrite_existing);
    CHECK(run("picture menu").state == TestState::Failed && fs::exists(diffPicture(p, "picture menu")));
    CHECK(approvePicture(p, "picture menu", "menu", error) && !fs::exists(diffPicture(p, "picture menu")) && run("picture menu").state == TestState::Passed);
    const TestResult measured = run("performance arena");
    CHECK(measured.state == TestState::Failed && measured.runs == 2 && measured.failures.size() == 1 && perfValue(measured.perf.values, "frame"));
#endif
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

void testProjectCheck([[maybe_unused]] const fs::path& root) {
    const fs::path p = root / "checked", engine = root / "checked_engine", tools = root / "checked_tools";
    write(p / "mealkit.project", bytes("@format project 1\nname g\nengine " + str(engine) + "\n"));
    write(p / "tests" / "good.scenario", bytes("\xEF\xBB\xBFseed 1\r\n\r\ntick 1 a == 1\r\n"));
    write(p / "tests" / "bad.scenario", bytes("seed 1\n\nspeed 2\ntick 1 a == 1\n"));
    write(p / "tests" / "cut.rec", bytes("MKINPUT1"));
    write(p / "tests" / "good.rec", randomRecording({5, 2, 10, ""}));
    write(p / "assets" / "effects" / "a.fx", bytes("@format effect 2\n"));
    write(p / "assets" / "ui" / "a.ui", bytes("@format scene 1\n"));
    write(p / "assets" / "a.table", bytes("@format table 1\n"));
    write(engine / "VERSION", bytes("0.9.70\n"));
    Project project;
    CHECK(readProject(str(p), project));
    const auto of = [](const ProjectCheck& c, const char* file) {
        for (const mkcontract::CheckedFile& f : c.files)
            if (f.file == file) return f.findings;
        return std::vector<mkcontract::Finding>{{true, -1, "not there"}};
    };
    const auto noted = [](const ProjectCheck& c, const char* text) { return std::any_of(c.notes.begin(), c.notes.end(), [&](const std::string& n) { return n.find(text) != std::string::npos; }); };
    ProjectCheck check = checkProject(project, {str(tools)});
    CHECK(check.files.size() == 8 && !check.passed() && check.failures.empty() && check.errors == 3);
    CHECK(of(check, "tests/good.scenario").empty() && of(check, "tests/good.rec").empty() && of(check, "assets/a.table").empty());
    CHECK(of(check, "tests/bad.scenario").size() == 1 && of(check, "tests/bad.scenario")[0].line == 3 && of(check, "tests/cut.rec").size() == 1 && of(check, "assets/ui/a.ui").size() == 1);
    CHECK(noted(check, "MkFx isn't installed") && noted(check, "MkUI isn't installed") && noted(check, "no built MkEditor") && !noted(check, "MkQA") && !noted(check, "MkAudio"));
    const std::string text = checkText(check);
    CHECK(text.find("good") == std::string::npos && checkText(check, true).find("CHECK ok tests/good.rec\n") != std::string::npos && text.find("CHECK FAIL tests/bad.scenario\n  error line 3: ") != std::string::npos);
#if !defined(_WIN32)
    // Tools made of scripts: one that checks, one that falls over, one that is too old and must not be started
    const auto tool = [&](const char* name, const char* keys, const std::string& script) {
        write(tools / name / "mealkit-tool.txt", bytes(std::string("@format tool 1\nname ") + name + "\nexe run\nprotocol 1\n" + keys));
        write(tools / name / "run", bytes("#!/bin/sh\n" + script));
        fs::permissions(tools / name / "run", fs::perms::owner_all);
    };
    write(p / "assets" / "ui" / "a.ui", bytes("board\n"));
    write(p / "assets" / "sounds.events", bytes("event a\n"));
    tool("MkFx", "checks 1\n", "[ \"$1 $2\" = '--check-files --project' ] || exit 9\necho 'CHECK FAIL assets/effects/a.fx'\necho '  error line 1: no emitter'\necho '  note: half of it'\necho 'CHECKED 1 file(s), 1 error(s), 0 warning(s)'\nexit 1\n");
    tool("MkUI", "checks 1\n", "echo 'CHECK ok assets/ui/a.ui'\necho oops\nexit 3\n");
    tool("MkAudio", "", "touch '" + str(root / "started") + "'\n");
    fs::remove(p / "tests" / "bad.scenario"), fs::remove(p / "tests" / "cut.rec");
    check = checkProject(project, {str(tools)});
    CHECK(check.errors == 1 && of(check, "assets/effects/a.fx").size() == 1 && noted(check, "MkFx: half of it") && noted(check, "MkAudio can't check files yet") && !fs::exists(root / "started"));
    CHECK(check.failures.size() == 1 && check.failures[0].find("MkUI ended with exit code 3") == 0 && check.failures[0].find("oops") != std::string::npos);
    // The game checks its own tuning: not built, built with an engine that can't, and one that can
    write(p / "assets" / "game.tuning", bytes("@format tuning 1\nsped 1\n"));
    check = checkProject(project, {str(tools)});
    CHECK(noted(check, "the game isn't built") && of(check, "assets/game.tuning").empty());
    const fs::path game = p / "build" / "Release" / "bin" / "g_headless";
    const auto built = [&](const std::string& script) {
        write(game, bytes("#!/bin/sh\n" + script));
        fs::permissions(game, fs::perms::owner_all);
        check = checkProject(project, {str(tools)});
    };
    built("echo 'Unknown option: --check-files'\nexit 1\n");
    CHECK(noted(check, "can't check files yet, so its tuning") && check.failures.size() == 1);
    built("[ \"$1 $2\" = '--check-files --project' ] || exit 9\necho 'CHECK ok assets/game.tuning'\necho \"  warning line 2: unknown field 'sped'\"\necho 'CHECKED 1 file(s), 0 error(s), 1 warning(s)'\n");
    CHECK(of(check, "assets/game.tuning").size() == 1 && of(check, "assets/game.tuning")[0].line == 2 && check.failures.size() == 1);
#endif
}

void testTests(const fs::path& root) {
    // A run that was ended by its limit failed, whatever it printed until then
    const ScenarioResult ended = scenarioResult("SCENARIO ok a.scenario checks=3\n", 0, 600.0, 600), passed = scenarioResult("SCENARIO ok a.scenario checks=3\n", 0, 1.5, 0);
    CHECK(ended.state == ScenarioResult::State::Failed && !ended.failures.empty() && ended.failures[0] == timeoutMessage(600));
    CHECK(passed.state == ScenarioResult::State::Passed && passed.failures.empty() && passed.seconds == 1.5);
    const MpTestResult endedGame = mpTestResult("", 1, 90.0, 90);
    CHECK(!endedGame.passed && endedGame.line == "FAIL: " + timeoutMessage(90) && endedGame.seconds == 90.0);

    // Build root: a project with build.bat, an engine sample (samples/<name> of a repo with engine/core), else the folder
    const fs::path engine = root / "eng";
    write(engine / "build.bat", bytes("x"));
    write(engine / "engine" / "core" / "x.h", bytes("x"));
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
    const std::vector<std::string> mp = mpTestArgs(sample, {});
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

// What the library says, in the window's language; what the game printed stays
void testReasons() {
    setLanguage("en");
    for (const char* english : {"no .save files in C:/game/tests/saves/old", "line 4: unknown key x", "\"run a\": there is no value fps", "player 2 == 3 (got 1)",
                                "no picture was drawn (exit code 3)", "FAIL: no end after 5 s: stopped\ncannot write to the trash /t"})
        CHECK(said(english) == english);
    mkkit::loadStrings({MKQA_SOURCE_DIR "/strings"});
    setLanguage("ko");
    const auto filled = [](const char* english, const char* value) { return trf(english, value); };
    CHECK(said("no .save files in C:/x") == filled("no .save files in %s", "C:/x"));
    // The more exact one of two that fit
    CHECK(said("cannot write to the trash /t") == filled("cannot write to the trash %s", "/t"));
    CHECK(said("cannot write /t") == filled("cannot write %s", "/t"));
    // A reason inside a reason, several lines, and an exit code behind a known or an unknown line
    CHECK(said("line 4: no value") == trf("line %s: %s", "4", tr("no value")));
    CHECK(said("no value\nthe game didn't run") == std::string(tr("no value")) + "\n" + tr("the game didn't run"));
    CHECK(said("no picture was drawn (exit code 3)") == std::string(tr("no picture was drawn")) + " " + filled("(exit code %s)", "3"));
    CHECK(said("[FATAL] device lost (exit code 3)") == "[FATAL] device lost " + filled("(exit code %s)", "3"));
    CHECK(said("frame 12.0 ms, usually 10.0 ms (20% more)") == trf("%s, usually %s (%s%% more)", "frame 12.0 ms", "10.0 ms", "20"));
    CHECK(said("tick 300 playerCount == 2 (got 1)") == "tick 300 playerCount == 2 (got 1)");
    setLanguage("en");
}

// Every tr()/trf()/trn() text of the app has its line in every strings/<code>.txt (mkkit/StringsTest.h)
void testTranslations() {
    CHECK(mkkit::checkStrings(MKQA_SOURCE_DIR "/tool", MKQA_SOURCE_DIR "/strings") == 0);
}

} // namespace

// The memory check's report line, and what doesn't run with it
void testMemoryCheck() {
    CHECK(memoryReport("ok\nPASS\n").empty());
    CHECK(memoryReport("a\n==7==ERROR: AddressSanitizer: heap-use-after-free on address 1\n  #0 x\n") == "memory check: ==7==ERROR: AddressSanitizer: heap-use-after-free on address 1");
    CHECK(memoryReport("sim.cpp:4:2: runtime error: signed integer overflow\r\n") == "memory check: sim.cpp:4:2: runtime error: signed integer overflow");
    RunSettings settings;
    settings.memoryCheck = true;
    TestItem picture;
    picture.kind = TestKind::Picture, picture.id = "picture start";
    RunTask task;
    std::string error;
    CHECK(!itemTask(Project{}, picture, {}, settings, task, error) && error.find("don't run") != std::string::npos);
    TestItem scenario;
    scenario.id = "arena";
    CHECK(!itemTask(Project{}, scenario, {}, settings, task, error) && error.find("Sanitize") != std::string::npos);
}

// Old saves: the folders are found, and the game's output is judged
void testSaves(const fs::path& root) {
    const fs::path dir = root / "saves_project";
    fs::create_directories(dir / "tests" / "saves" / "v1");
    fs::create_directories(dir / "tests" / "saves" / "empty");
    std::ofstream(dir / "tests" / "saves" / "v1" / "progress.save") << "# MealKit save (P)\nversion 1\n";
    Project project;
    project.directory = dir.string();
    const std::vector<TestItem> items = projectTests(project);
    CHECK(items.size() == 1 && items[0].kind == TestKind::Save && items[0].id == "save v1");
    const std::vector<std::string> files = {"progress.save"};
    const std::string loaded = "[info] Save loaded: /tmp/x/saves/progress.save (version 1)\n";
    CHECK(saveProblem(files, loaded, 0).empty());
    CHECK(saveProblem(files, "[info] started\n", 0).find("never loaded progress.save") != std::string::npos);
    CHECK(saveProblem(files, "[warn] Save problem: /tmp/x/saves/progress.save: unknown field 'coins'\n" + loaded, 0).find("unknown field") != std::string::npos);
    CHECK(saveProblem(files, "Unknown option: --user-folder\n", 2).find("newer one") != std::string::npos);
    CHECK(!saveProblem(files, loaded, 1).empty());
}

// The screen check: which screens MkUI checked, and what doesn't fit
void testScreens(const fs::path& root) {
    const fs::path dir = root / "screens_project";
    fs::create_directories(dir / "assets" / "ui");
    std::ofstream(dir / "assets" / "ui" / "menu.ui") << "x\n";
    Project project;
    project.directory = dir.string();
    const std::vector<TestItem> items = projectTests(project);
    CHECK(items.size() == 2 && items[0].id == "screens" && items[1].name == "pseudo");
    uint32_t screens = 0, failed = 0;
    std::vector<std::string> problems;
    CHECK(parseScreenCheck("LAYOUT ok ui/hud.ui: 4 view(s)\n  note: a: contrast\nLAYOUT FAIL ui/menu.ui: 4 view(s)\r\n  title: the text is cut [de 1280x720]\nLAYOUT FAIL: 2 screen(s), 1 failed\n", screens, failed, problems));
    CHECK(screens == 2 && failed == 1 && problems.size() == 1 && problems[0] == "ui/menu.ui: title: the text is cut [de 1280x720]");
    CHECK(!parseScreenCheck("LAYOUT ok ui/hud.ui: 4 view(s)\n", screens, failed, problems));
}

// Balance runs: what the matches print, added up
void testBalance() {
    const BalanceMatch a = parseBalanceMatch("PICK 0 body 1\r\nPICK 1 body 2\nROUND 1 ticks 120 winner 1\nROUND 2 ticks 60 winner 0 slots 3\n"
                                             "EVENT Jump 4 2,2\nEVENT Break 0 0,0\nSTATE slots[].score 2\nSTATE slots[].score 3\nSTATE holder 4294967295\nFINAL tick=9 hash=ab desync=0\n");
    CHECK(a.rounds.size() == 2 && a.rounds[0].winners == 2 && a.rounds[1].winners == 3 && a.picks.size() == 2 && a.hash == "ab");
    CHECK(a.values.at("slots[].score") == 5.0 && !a.values.count("holder") && a.events.size() == 2);
    BalanceResult result;
    result.totals[0].add(a);
    result.totals[0].add(parseBalanceMatch("PICK 0 body 2\nROUND 1 ticks 60 winner -\nEVENT Jump 0 0\nEVENT Break 0 0\nFINAL tick=9 hash=cd\n"));
    const BalanceTotals& t = result.totals[0];
    CHECK(t.matches == 2 && t.rounds == 3 && t.unwon == 1 && t.shortest == 60 && t.longest == 120 && t.outcomes.size() == 2);
    CHECK(t.choices.at("body 1").picked == 1 && t.choices.at("body 1").rounds == 2 && t.choices.at("body 1").won == 1);
    CHECK(t.choices.at("body 2").picked == 2 && t.choices.at("body 2").rounds == 3 && t.choices.at("body 2").won == 2);
    CHECK(t.events.at("Jump").times == 4 && t.events.at("Jump").matches == 1 && t.events.at("Break").times == 0);
    CHECK(t.values.at("slots[].score").low == 0.0 && t.values.at("slots[].score").high == 5.0);
    BalanceSettings settings;
    Project project;
    project.tickRate = 60;
    const auto said = [&](const char* text) {
        for (const std::string& note : balanceNotes(settings, result))
            if (note.find(text) != std::string::npos) return true;
        return false;
    };
    CHECK(said("Never happened in any match: Break.") && !said("exactly the same"));
    const BalanceMatch same = parseBalanceMatch("ROUND 1 ticks 60 winner 0\nFINAL tick=9 hash=ee\n");
    result.totals[0] = {};
    for (int i = 0; i < 100; ++i) result.totals[0].add(same);
    CHECK(said("exactly the same"));
    for (int i = 0; i < 20; ++i) result.totals[0].add(parseBalanceMatch("ROUND 1 ticks 60 winner 1\nFINAL tick=9 hash=ff\n"));
    CHECK(said("Side 1 wins far more"));
    CHECK(balanceText(project, settings, result).find("Won by side 1") != std::string::npos);
    CHECK(balanceHtml("<game>", project, settings, result).find("&lt;game&gt; balance") != std::string::npos);
    settings.seconds = 10.0;
    const std::vector<std::string> args = balanceArgs(project, "headless", settings, 7, false);
    CHECK(args.size() > 6 && args[2] == "7" && args[4] == "600");
}

// The daily schedule: its script and the lines of a crontab
void testSchedule() {
    unsigned hour = 0, minute = 0;
    CHECK(scheduleTime("03:05", hour, minute) && hour == 3 && minute == 5);
    CHECK(!scheduleTime("24:00", hour, minute) && !scheduleTime("3:00", hour, minute));
    const std::string name = scheduleName("/work/My Game/");
    CHECK(name == scheduleName("/work/My Game") && name != scheduleName("/other/My Game") && name.rfind("MkQA My-Game ", 0) == 0);
    CHECK(scheduleScript({"/a b/MkQA", "--tag", "it's"}, false) == "#!/bin/sh\n'/a b/MkQA' '--tag' 'it'\\''s'\n");
    CHECK(scheduleScript({"C:\\x\\MkQA.exe", "100%"}, true).find("\"C:\\x\\MkQA.exe\" \"100%%\"") != std::string::npos);
    const std::string line = cronLine(name, 3, 5, "/u/s.sh");
    CHECK(line == "5 3 * * * /bin/sh '/u/s.sh' # " + name);
    const std::string other = "1 1 * * * backup\n";
    CHECK(crontabWith(other, name, line) == other + line + "\n");
    CHECK(crontabWith(other + line + "\n", name, cronLine(name, 4, 0, "/u/s.sh")) == other + cronLine(name, 4, 0, "/u/s.sh") + "\n");
    CHECK(crontabWith(other + line + "\n", name, "") == other);
}

void testBisect() {
    for (size_t commits = 1; commits <= 9; ++commits)
        for (size_t broke = 0; broke < commits; ++broke) {
            size_t asked = 0;
            const BisectRange r = bisect(commits, [&](size_t i) { return ++asked, i >= broke ? Verdict::Bad : Verdict::Good; });
            CHECK(r.first == broke && r.last == broke && !r.stopped && asked <= 4);
        }
    // Commits 3 and 4 don't build, 4 broke it: it is one of 3, 4 or 5
    const BisectRange r = bisect(8, [](size_t i) { return i == 3 || i == 4 ? Verdict::Skip : i > 4 ? Verdict::Bad : Verdict::Good; });
    CHECK(r.first == 3 && r.last == 5);
    CHECK(bisect(5, [](size_t) { return Verdict::Good; }, [] { return true; }).stopped);

    std::vector<BuildRecord> builds(3);
    builds[0].commit = "aaa111", builds[1].commit = "bbb222+", builds[2].commit = "ccc333";
    for (BuildRecord& b : builds) b.tests.push_back({"t", TestState::Passed, 1.0, 1, 0, "", ""});
    builds[2].tests[0].state = TestState::Failed;
    CHECK(lastPassedCommit(builds, "t") == "aaa111"); // not the one built with uncommitted files
    CHECK(lastPassedCommit(builds, "other").empty());
}

void testMute(const fs::path& root) {
    Project project;
    project.directory = (root / "muted").string();
    fs::create_directories(root / "muted");
    std::string error;
    CHECK(readMuted(project).empty());
    CHECK(muteTest(project, {"bot [seed 2]", "2027-01-05", "issue #3 | really"}, error));
    CHECK(muteTest(project, {"mp_test", "", "port"}, error));
    CHECK(muteTest(project, {"bot [seed 2]", "2027-02-01", "again"}, error));
    const std::vector<Muted> muted = readMuted(project);
    CHECK(muted.size() == 2);
    CHECK(mutedTest(muted, "bot [seed 2]", "2027-02-01 10:00") != nullptr);
    CHECK(mutedTest(muted, "bot [seed 2]", "2027-02-02 10:00") == nullptr);
    CHECK(mutedTest(muted, "mp_test", "2099-01-01") != nullptr);
    CHECK(mutedTest(muted, "bot", "2027-01-01") == nullptr);
    CHECK(unmuteTest(project, "mp_test", error) && readMuted(project).size() == 1);
    CHECK(dateAfter("2026-12-31 09:00", 14) == "2027-01-14");
    CHECK(dateAfter("2028-02-28", 1) == "2028-02-29");
}

void testHealth() {
    const auto report = [](Kind kind, const char* version, const char* site, const char* stamp) {
        Report r;
        r.loaded = true, r.entry.kind = kind, r.entry.name = stamp, r.entry.stamp = stamp;
        r.info = {{"gameVersion", version}};
        r.crashSite = site, r.crashKey = site;
        return r;
    };
    const std::vector<Report> reports = {report(Kind::Crash, "0.10.0", "at A", "3"), report(Kind::Crash, "0.10.0", "at B", "4"), report(Kind::Crash, "0.9.0", "at A", "1"),
                                         report(Kind::Bug, "0.9.0", "", "2"), report(Kind::Replay, "0.10.0", "", "5")};
    const std::vector<VersionHealth> v = versionHealth(reports);
    CHECK(v.size() == 2 && v[0].version == "0.10.0" && v[1].version == "0.9.0");
    CHECK(v[0].crashes == 2 && v[0].places == 2 && v[0].matches == 1 && v[0].added.size() == 1 && v[0].added[0] == 1);
    CHECK(v[1].crashes == 1 && v[1].bugs == 1 && v[1].added.empty());
    CHECK(healthText(v, reports).find("new: at B") != std::string::npos);
}

void testFrames() {
    CHECK(parseFrames("").empty());
    const std::vector<float> frames = parseFrames("16.6\n16.7\n40.0\n16.5\n24.0\n");
    CHECK(frames.size() == 5);
    CHECK(hitches(frames).size() == 1 && hitches(frames)[0] == 2);
    CHECK(hitches(parseFrames("2\n2\n5\n2\n")).empty()); // twice as long, but too short to notice

    // Which part of the game a hitch went into: against what that part takes in a normal frame
    const std::vector<float> slowOnes = parseFrames("10\n10\n50\n10\n10\n40\n10\n");
    const ZoneFrames zones = parseZones("render\tmy system\n6\t1\n6\t1\n7\t40\n6\t1\n6\n6\t1\n6\t1\n"); // a short line: a part that hadn't run
    CHECK(zones.names.size() == 2 && zones.names[1] == "my system" && zones.frames.size() == 7 && zones.frames[4][1] == 0.0f);
    const std::vector<HitchBlame> blames = blameHitches(slowOnes, zones);
    CHECK(blames.size() == 2 && blames[0].frame == 2 && blames[0].name == "my system" && blames[0].ms == 40.0f && blames[0].usual == 1.0f);
    CHECK(blames.size() == 2 && blames[1].name.empty() && blames[1].ms == 33.0f && blames[1].usual == 3.0f); // nothing timed took more
    std::vector<HitchSystem> systems = hitchSystems(slowOnes, blames);
    CHECK(systems.size() == 2 && systems[0].name == "my system" && systems[0].count == 1 && systems[0].frame == 50.0f && systems[0].at > 0.019f && systems[0].at < 0.021f);
    addHitchSystems(systems, {{"my system", 2, 60.0f, 1.0f, 70.0f, 3.0f}}); // of another run: the counts add up, the worst one stays
    CHECK(systems[0].count == 3 && systems[0].ms == 60.0f && systems[0].frame == 70.0f);
    CHECK(hitchText(systems[0]) == "my system: 60.0 ms (a normal frame: 1.0 ms), in 3 hitch(es), the worst frame 70 ms at 3.0 s");
    CHECK(hitchText(systems[1]).rfind("outside the timed parts: 33.0 ms", 0) == 0);
    CHECK(blameHitches(slowOnes, parseZones("")).empty() && blameHitches(slowOnes, parseZones("render\n1\n")).empty()); // an older engine, another run's file
}

void testCoverage() {
    const std::string lcov = "SF:/g/source/a.cpp\nDA:1,1\nLF:10\nLH:5\nend_of_record\nSF:/g/build/x.h\nLF:4\nLH:4\nend_of_record\nSF:/engine/y.cpp\nLF:9\nLH:1\nend_of_record\nSF:/g/source/b.cpp\nLF:10\nLH:0\nend_of_record\n";
    const Coverage c = parseLcov(lcov, "/g");
    CHECK(c.files.size() == 2 && c.files[0].file == "source/b.cpp" && c.lines == 20 && c.hit == 5);
    CHECK(coverageText(c).find("25.0%  5/20") != std::string::npos);
    CHECK(parseLcov(lcov, "C:\\g").files.empty());
}

void testNotify() {
    CHECK(notifyBody("https://hooks.slack.com/x", "a \"b\"\n\\") == "{\"text\": \"a \\\"b\\\"\\n\\\\\"}");
    CHECK(notifyBody("https://discord.com/api/webhooks/1/x", "hi") == "{\"content\": \"hi\"}");
    CHECK(isWebAddress("https://example.com/hook"));
    CHECK(!isWebAddress("file:///etc/passwd") && !isWebAddress("@x") && !isWebAddress("https://a b"));
    CHECK(lastLines("a\nb\nc\n", 2) == "b\nc" && lastLines("a", 5) == "a" && lastLines("", 3).empty());
}

int main() {
    testSchedule();
    testMemoryCheck();
    std::error_code ec;
    // The real name of the folder, as projects report theirs: the temp folder can be a link (macOS) or a short name (RUNNER~1)
    const fs::path root = fs::weakly_canonical(fs::temp_directory_path(), ec) / "mkqa_tests";
    fs::remove_all(root, ec);
    fs::create_directories(root);
    testRecording();
    testZip(root);
    testReports(root);
    testCrashes(root);
    testStacks(root);
    testTriage(root);
    testScenarios(root);
    testRunner(root);
    testHistory(root);
    testDesync(root);
    testPerformance(root);
    testPictures(root);
    testSaves(root);
    testScreens(root);
    testJunit();
    testBalance();
    testBisect();
    testMute(root);
    testHealth();
    testNotify();
    testCoverage();
    testFrames();
    testProject(root);
    testProjectCheck(root);
    testTests(root);
    testFiles(root);
    testReasons();
    testTranslations();
    fs::remove_all(root, ec);
    if (g_failures) {
        std::printf("FAIL (%d)\n", g_failures);
        return 1;
    }
    std::printf("PASS\n");
    return 0;
}
