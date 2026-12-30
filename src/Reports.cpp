#include "mkqa/Reports.h"
#include "mkqa/Tests.h"
#include "mkqa/Triage.h"

#include "Inflate.h"

#include <mkcontract/Files.h>
#include <mkcontract/Project.h>
#include <mkcontract/Text.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <unordered_map>

namespace fs = std::filesystem;

namespace mkqa {
namespace {

constexpr uint32_t kLocalSig = 0x04034b50, kCentralSig = 0x02014b50, kEndSig = 0x06054b50;
constexpr uint32_t kInputBytes = 8;        // engine net::kInputBytes (per player per tick)
constexpr uint32_t kMaxPlayers = 8;        // engine net::kMaxPlayers
constexpr size_t kStampLength = 16;        // "YYYY-MM-DD_HH-MM"
constexpr size_t kMaxEntryBytes = size_t(1) << 30; // of one file in a zip: a broken size would ask for all the memory there is

uint64_t get(const uint8_t* p, int bytes) {
    uint64_t v = 0;
    for (int i = 0; i < bytes; ++i) v |= static_cast<uint64_t>(p[i]) << (8 * i);
    return v;
}

uint32_t crc32(const uint8_t* data, size_t size) {
    // Eight bytes at a time (slicing-by-8): screenshots and dumps are megabytes. table[k][b] = the CRC of b followed by k zero bytes
    static const auto table = [] {
        std::array<std::array<uint32_t, 256>, 8> t{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[0][i] = c;
        }
        for (uint32_t i = 0; i < 256; ++i)
            for (size_t k = 1; k < 8; ++k) t[k][i] = t[0][t[k - 1][i] & 0xFF] ^ (t[k - 1][i] >> 8);
        return t;
    }();
    uint32_t c = 0xFFFFFFFFu;
    size_t i = 0;
    for (; i + 8 <= size; i += 8) {
        const uint8_t* p = data + i;
        const uint32_t low = c ^ (uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24);
        c = table[7][low & 0xFF] ^ table[6][(low >> 8) & 0xFF] ^ table[5][(low >> 16) & 0xFF] ^ table[4][low >> 24] ^
            table[3][p[4]] ^ table[2][p[5]] ^ table[1][p[6]] ^ table[0][p[7]];
    }
    for (; i < size; ++i) c = table[0][(c ^ data[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

// Stored, the only kind the engine reads (core/Zip.cpp)
std::string storedZip(const std::vector<ZipEntry>& files) {
    std::string out, central;
    const auto put = [](std::string& to, uint64_t v, int bytes) {
        for (int i = 0; i < bytes; ++i) to += static_cast<char>(v >> (8 * i));
    };
    for (const ZipEntry& f : files) {
        const size_t offset = out.size();
        // Version, flags (UTF-8 names), method, time, date, CRC, both sizes, name length, extra length: the same in both headers
        std::string header;
        put(header, 20, 2), put(header, 0x0800, 2), put(header, 0, 2), put(header, 0, 2), put(header, 0x21, 2);
        put(header, crc32(f.data.data(), f.data.size()), 4);
        put(header, f.data.size(), 4), put(header, f.data.size(), 4), put(header, f.name.size(), 2), put(header, 0, 2);
        put(out, kLocalSig, 4);
        out += header + f.name;
        out.append(reinterpret_cast<const char*>(f.data.data()), f.data.size());
        put(central, kCentralSig, 4), put(central, 20, 2);
        central += header;
        put(central, 0, 2), put(central, 0, 2), put(central, 0, 2), put(central, 0, 4), put(central, offset, 4);
        central += f.name;
    }
    const size_t start = out.size();
    out += central;
    put(out, kEndSig, 4), put(out, 0, 4), put(out, files.size(), 2), put(out, files.size(), 2);
    put(out, central.size(), 4), put(out, start, 4), put(out, 0, 2);
    return out;
}

bool readBytes(const std::string& path, std::vector<uint8_t>& out) {
    std::ifstream in(mkcontract::pathOf(path), std::ios::binary);
    if (!in) return false;
    in.seekg(0, std::ios::end);
    const std::streamoff size = in.tellg();
    if (size < 0) return false; // a folder
    in.seekg(0);
    out.resize(static_cast<size_t>(size));
    in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(size));
    out.resize(static_cast<size_t>(in.gcount())); // it got shorter meanwhile
    return true;
}

std::string environment(const char* name) {
#if defined(_WIN32)
    char* value = nullptr;
    size_t size = 0;
    if (_dupenv_s(&value, &size, name) != 0 || !value) return {};
    std::string out(value);
    std::free(value);
    return out;
#else
    const char* value = std::getenv(name);
    return value ? value : "";
#endif
}

bool isDigit(char c) { return c >= '0' && c <= '9'; }

// "2026-10-28_13-53[-n]" → stamp "2026-10-28 13:53" and n (1 without a suffix). false if the name isn't a stamp
bool parseStamp(const std::string& name, std::string& stamp, uint32_t& n) {
    if (name.size() < kStampLength) return false;
    static const char* pattern = "dddd-dd-dd_dd-dd";
    for (size_t i = 0; i < kStampLength; ++i)
        if (pattern[i] == 'd' ? !isDigit(name[i]) : name[i] != pattern[i]) return false;
    n = 1;
    if (name.size() > kStampLength) {
        if (name[kStampLength] != '-' || name.size() == kStampLength + 1) return false;
        n = 0;
        for (size_t i = kStampLength + 1; i < name.size(); ++i) {
            if (!isDigit(name[i])) return false;
            n = n * 10 + static_cast<uint32_t>(name[i] - '0');
        }
    }
    stamp = name.substr(0, 10) + " " + name.substr(11, 2) + ":" + name.substr(14, 2);
    return true;
}

void addFolder(std::vector<Entry>& out, const std::string& folder, const char* extension, Kind kind) {
    std::error_code ec;
    for (fs::directory_iterator it(mkcontract::pathOf(folder), ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        const fs::path& p = it->path();
        if (mkcontract::utf8Of(p.extension()) != extension) continue;
        Entry e;
        e.kind = kind;
        e.path = mkcontract::utf8Of(p);
        e.name = mkcontract::utf8Of(p.stem());
        e.bytes = static_cast<uint64_t>(it->file_size(ec));
        e.stamp = stampOf(e.name);
        if (e.name == "new" || e.name == "current") continue; // the engine's half-written zip / the match being recorded
        out.push_back(std::move(e));
    }
}

std::string text(const std::vector<uint8_t>& data) { return std::string(data.begin(), data.end()); }

std::string hexText(uint64_t v) {
    char s[24];
    std::snprintf(s, sizeof(s), "%llx", static_cast<unsigned long long>(v));
    return s;
}

// The log's last error, when it is among the last lines: what an assertion or a check said before the crash. "" otherwise
std::string lastError(const std::string& log) {
    const std::vector<std::string> lines = mkcontract::splitLines(log);
    int seen = 0;
    for (size_t i = lines.size(); i-- > 0 && seen < 5;) {
        if (mkcontract::trim(lines[i]).empty()) continue;
        ++seen;
        const size_t at = lines[i].find("][ERROR] "); // engine core/Log.cpp "[seconds][LEVEL] message"
        if (at != std::string::npos) return mkcontract::trim(lines[i].substr(at + 9));
    }
    return {};
}

// The same kind of crash on every system: Windows names the exception, the others the signal
std::string reasonClass(const std::string& reason) {
    if (reason.rfind("c0000005", 0) == 0 || reason == "signal 11" || reason == "signal 10" || reason == "signal 7") return "bad address";
    if (reason.find("(abort)") != std::string::npos || reason == "signal 6") return "abort";
    return reason;
}

// The place and the key by the call stack. false: it says nothing about the game's own code
bool siteFromStack(Report& r) {
    const std::string key = stackKey(r.stack);
    const StackFrame* frame = crashFrame(r.stack);
    if (key.empty() || !frame) return false;
    // On Windows an abort runs through the C runtime inside the game itself: without names every one of them looks the same
    if (frame->places.empty() && r.crashReason.find("(abort)") != std::string::npos) return false;
    r.crashSite = r.crashReason + " at " + frameText(*frame);
    if (const std::string error = reasonClass(r.crashReason) == "abort" ? lastError(r.log) : std::string(); !error.empty()) r.crashSite += ": " + error;
    r.crashKey = reasonClass(r.crashReason) + " at " + key;
    return true;
}

void findCrashSite(Report& r, const std::vector<uint8_t>& dump) {
    std::string& reason = r.crashReason;
    std::string place;
    for (const std::string& line : mkcontract::splitLines(r.crash)) {
        if (line == "stack:") break;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = mkcontract::trim(line.substr(0, eq)), value = mkcontract::trim(line.substr(eq + 1));
        if (key == "exception") reason = value;
        if (key == "signal") reason = "signal " + value;
        if (key == "place") place = value;
    }
    r.stack = parseStack(r.crash);
    if (!r.stack.build.empty() && siteFromStack(r)) return; // reports of the engine since 0.9.66
    DumpSite site;
    const bool abort = reason.find("(abort)") != std::string::npos; // raised by the engine's handler: the address is always Windows' RaiseException
    if (!abort && readDumpSite(dump, site) && !site.module.empty()) {
        std::string path = site.module;
        for (char& c : path)
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        r.crashSite = hexText(site.code) + " at " + site.module.substr(site.module.find_last_of("\\/") + 1) + "+0x" + hexText(site.offset);
        // Inside a Windows library (memcpy, heap checks) the place says nothing about who called it
        if (path.find("\\windows\\") == std::string::npos) r.crashKey = r.crashSite + " " + hexText(site.stamp);
        return;
    }
    // A tool's report outside Windows (MkKit Crash.h) names the place itself, but not the build: its version stands in for that
    if (!place.empty()) {
        r.crashSite = reason + " at " + place;
        r.crashKey = r.crashSite + " " + r.value("version");
        return;
    }
    const std::string error = lastError(r.log);
    r.crashSite = error.empty() ? reason : reason + ": " + error;
    if (error.empty()) return;
    r.crashKey = reason + ": ";
    const bool exact = error.rfind("Assertion failed", 0) == 0; // names its line; other messages carry ids and counts
    for (const char c : error)
        if (exact || !isDigit(c)) r.crashKey += c;
}

} // namespace

bool readZip(const std::string& path, std::vector<ZipEntry>& out, std::string& error) {
    out.clear();
    std::vector<uint8_t> bytes;
    if (!readBytes(path, bytes)) {
        error = "cannot open " + path;
        return false;
    }
    // The end record is searched from the back (a comment may follow it)
    size_t end = bytes.size() >= 22 ? bytes.size() - 22 : SIZE_MAX;
    for (; end != SIZE_MAX; --end)
        if (get(&bytes[end], 4) == kEndSig) break;
    if (end == SIZE_MAX) {
        error = "not a zip file";
        return false;
    }
    const uint32_t count = static_cast<uint32_t>(get(&bytes[end + 10], 2));
    size_t p = static_cast<size_t>(get(&bytes[end + 16], 4));
    for (uint32_t i = 0; i < count; ++i) {
        if (p + 46 > bytes.size() || get(&bytes[p], 4) != kCentralSig) {
            error = "broken zip directory";
            return false;
        }
        const bool encrypted = (get(&bytes[p + 8], 2) & 1) != 0;
        const uint32_t method = static_cast<uint32_t>(get(&bytes[p + 10], 2));
        const uint32_t crc = static_cast<uint32_t>(get(&bytes[p + 16], 4));
        const size_t packed = static_cast<size_t>(get(&bytes[p + 20], 4));
        const size_t size = static_cast<size_t>(get(&bytes[p + 24], 4));
        const size_t nameLength = static_cast<size_t>(get(&bytes[p + 28], 2));
        const size_t skip = nameLength + get(&bytes[p + 30], 2) + get(&bytes[p + 32], 2);
        const size_t local = static_cast<size_t>(get(&bytes[p + 42], 4));
        if (p + 46 + skip > bytes.size() || local + 30 > bytes.size()) {
            error = "broken zip directory";
            return false;
        }
        ZipEntry e;
        e.name.assign(reinterpret_cast<const char*>(&bytes[p + 46]), nameLength);
        p += 46 + skip;
        if (get(&bytes[local], 4) != kLocalSig) {
            error = "broken entry " + e.name;
            return false;
        }
        if (encrypted || (method != 0 && method != 8)) {
            error = encrypted ? "encrypted entry " + e.name : "entry " + e.name + " is compressed in a way that isn't read (method " + std::to_string(method) + ")";
            return false;
        }
        const size_t data = local + 30 + get(&bytes[local + 26], 2) + get(&bytes[local + 28], 2);
        bool good = data + packed <= bytes.size() && size <= kMaxEntryBytes && (method == 8 || size == packed);
        if (good) {
            const uint8_t* from = bytes.data() + data;
            e.compressed = method == 8;
            if (e.compressed) {
                e.data.resize(size);
                good = inflate(from, packed, e.data.data(), size);
            } else {
                e.data.assign(from, from + size);
            }
        }
        if (!good || crc32(e.data.data(), e.data.size()) != crc) {
            error = "broken entry " + e.name;
            return false;
        }
        out.push_back(std::move(e));
    }
    return true;
}

bool readReportFiles(const std::string& path, std::vector<ZipEntry>& out, bool& repacked, std::string& error) {
    repacked = false;
    std::vector<ZipEntry> all;
    out.clear();
    if (!readZip(path, all, error)) return false;
    for (ZipEntry& e : all) {
        const size_t slash = e.name.find_last_of("/\\"); // some Windows programs write the wrong one
        repacked = repacked || e.compressed || slash != std::string::npos;
        if (slash != std::string::npos) e.name.erase(0, slash + 1);
        if (e.name.empty()) continue; // a folder
        if (std::none_of(out.begin(), out.end(), [&](const ZipEntry& o) { return o.name == e.name; })) out.push_back(std::move(e));
    }
    return true;
}

Recording readRecording(const std::vector<uint8_t>& bytes) {
    Recording r;
    constexpr size_t kHeaderBytes = 8 + 4 + 4 + 8 + 4 + 4 + 8;
    if (bytes.size() < kHeaderBytes || std::memcmp(bytes.data(), "MKINPUT1", 8) != 0) {
        r.error = "not a MealKit input recording";
        return r;
    }
    const uint8_t* p = bytes.data() + 8;
    const uint8_t* end = bytes.data() + bytes.size();
    r.version = static_cast<uint32_t>(get(p, 4));
    r.players = static_cast<uint32_t>(get(p + 4, 4));
    r.seed = get(p + 8, 8);
    r.contentHash = get(p + 24, 8);
    p += 32;
    if (r.version < 1 || r.version > 3) {
        r.error = "unsupported recording version " + std::to_string(r.version);
        return r;
    }
    if (r.players == 0 || r.players > kMaxPlayers) {
        r.error = "bad player count";
        return r;
    }
    if (r.version >= 3)
        for (uint32_t i = 0; i < r.players; ++i) { // loadouts: 1 byte size + bytes
            if (p >= end || static_cast<size_t>(end - p) < 1u + *p) {
                r.error = "truncated loadouts";
                return r;
            }
            p += 1 + *p;
        }
    const size_t inputs = r.players * kInputBytes;
    for (;;) {
        if (static_cast<size_t>(end - p) < inputs + (r.version >= 2 ? 2u : 0u) + 8u) break;
        p += inputs;
        if (r.version >= 2) {
            const size_t commands = static_cast<size_t>(get(p, 2));
            if (static_cast<size_t>(end - p) < 2 + commands + 8) break;
            p += 2 + commands;
        }
        p += 8; // state hash
        ++r.ticks;
    }
    r.valid = true;
    return r;
}

const char* kindName(Kind kind) {
    switch (kind) {
    case Kind::Bug: return "bug";
    case Kind::Crash: return "crash";
    case Kind::Replay: return "replay";
    case Kind::Desync: return "desync";
    }
    return "?";
}

std::string stampOf(const std::string& name) {
    std::string stamp;
    uint32_t n = 0;
    return parseStamp(name, stamp, n) ? stamp : std::string();
}

std::string timeStamp(const std::string& file) {
    std::error_code ec;
    const fs::file_time_type written = fs::last_write_time(mkcontract::pathOf(file), ec);
    if (ec) return {};
    const auto age = fs::file_time_type::clock::now() - written; // file times have a clock of their own
    const std::time_t t = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now() - std::chrono::duration_cast<std::chrono::system_clock::duration>(age));
    std::tm local{};
#if defined(_WIN32)
    localtime_s(&local, &t);
#else
    localtime_r(&t, &local);
#endif
    char text[32];
    std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &local);
    return text;
}

void sortEntries(std::vector<Entry>& entries) {
    const auto key = [](const Entry& e) {
        std::string stamp;
        uint32_t n = 0;
        parseStamp(e.name, stamp, n);
        std::string name = e.name;
        if (e.kind == Kind::Desync && e.stamp.size() == kStampLength) name = e.stamp, name[10] = '_', name[13] = '-'; // its name has no time
        return std::pair(name.substr(0, std::min(name.size(), kStampLength)), n);
    };
    std::vector<std::pair<std::pair<std::string, uint32_t>, Entry>> all;
    for (Entry& e : entries) {
        auto k = key(e);
        all.emplace_back(std::move(k), std::move(e));
    }
    std::stable_sort(all.begin(), all.end(), [](const auto& a, const auto& b) { return a.first != b.first ? a.first > b.first : a.second.kind < b.second.kind; });
    entries.clear();
    for (auto& [k, e] : all) entries.push_back(std::move(e));
}

namespace {
void addDesyncs(std::vector<Entry>& out, const std::string& folder) {
    std::error_code ec;
    for (fs::directory_iterator it(mkcontract::pathOf(folder), ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code failed;
        const std::string name = mkcontract::utf8Of(it->path().stem());
        const size_t player = name.rfind("_p");
        if (!it->is_regular_file(failed) || it->path().extension() != ".txt" || name.rfind("desync_", 0) != 0 || player == std::string::npos ||
            name.find_first_not_of("0123456789", player + 2) != std::string::npos || name.size() == player + 2)
            continue;
        Entry e;
        e.kind = Kind::Desync;
        e.path = mkcontract::utf8Of(it->path());
        e.parts = {e.path};
        e.name = name.substr(0, player);
        e.stamp = timeStamp(e.path);
        e.bytes = static_cast<uint64_t>(it->file_size(failed));
        out.push_back(std::move(e));
    }
}
} // namespace

void joinDesyncs(std::vector<Entry>& entries) {
    std::vector<Entry> out;
    std::unordered_map<std::string, size_t> known;
    const auto file = [](const std::string& path) { return path.substr(path.find_last_of("/\\") + 1); };
    for (Entry& e : entries) {
        const auto it = e.kind == Kind::Desync ? known.find(e.name) : known.end();
        if (it == known.end()) {
            if (e.kind == Kind::Desync) known[e.name] = out.size();
            out.push_back(std::move(e));
            continue;
        }
        Entry& one = out[it->second];
        for (std::string& part : e.parts) // the same player's from here and from the shared folder: one is enough
            if (std::none_of(one.parts.begin(), one.parts.end(), [&](const std::string& p) { return file(p) == file(part); })) one.parts.push_back(std::move(part));
        if (one.from.empty()) one.from = e.from;
        one.stamp = std::max(one.stamp, e.stamp);
    }
    for (Entry& e : out) {
        if (e.kind != Kind::Desync) continue;
        std::sort(e.parts.begin(), e.parts.end(), [&](const std::string& a, const std::string& b) {
            const std::string x = file(a), y = file(b);
            return x.size() != y.size() ? x.size() < y.size() : x < y; // p2 before p10
        });
        e.path = e.parts[0];
        e.bytes = 0;
        for (const std::string& p : e.parts) {
            std::error_code ec;
            const auto size = fs::file_size(mkcontract::pathOf(p), ec);
            if (!ec) e.bytes += static_cast<uint64_t>(size);
        }
    }
    entries = std::move(out);
}

std::vector<Entry> listEntries(const std::string& gameFolder, const std::string& project) {
    std::vector<Entry> all;
    addFolder(all, mkcontract::joinPath(gameFolder, "bugreports"), ".zip", Kind::Bug);
    addFolder(all, mkcontract::joinPath(gameFolder, "crash"), ".zip", Kind::Crash);
    addFolder(all, mkcontract::joinPath(gameFolder, "replays"), ".rec", Kind::Replay);
    addDesyncs(all, mkcontract::joinPath(gameFolder, "desync"));
    if (!project.empty()) addDesyncs(all, mkcontract::utf8Of(mkcontract::pathOf(project) / "build" / "desync"));
    joinDesyncs(all);
    sortEntries(all);
    return all;
}

bool fileEntry(const std::string& path, Entry& out, std::string& error) {
    out = Entry{};
    const fs::path p = mkcontract::pathOf(path);
    std::error_code ec;
    if (!fs::is_regular_file(p, ec)) {
        error = "no such file";
        return false;
    }
    std::string extension = mkcontract::utf8Of(p.extension());
    for (char& c : extension)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    if (extension == ".txt") { // one dump brings the others of its desync that lie beside it
        std::vector<Entry> all;
        addDesyncs(all, mkcontract::utf8Of(fs::absolute(p, ec).parent_path()));
        const std::string name = mkcontract::utf8Of(p.stem());
        std::erase_if(all, [&](const Entry& e) { return name.rfind(e.name + "_p", 0) != 0; });
        joinDesyncs(all);
        if (!all.empty()) {
            out = std::move(all[0]);
            return true;
        }
    }
    if (extension != ".rec" && extension != ".zip") {
        error = "not a recording (.rec), a report (.zip) or a desync dump (desync_....txt)";
        return false;
    }
    out.path = path;
    out.name = mkcontract::utf8Of(p.stem());
    out.bytes = static_cast<uint64_t>(fs::file_size(p, ec));
    out.stamp = stampOf(out.name);
    out.kind = Kind::Replay;
    if (extension == ".rec") return true;
    out.kind = Kind::Bug;
    std::vector<ZipEntry> files;
    bool repacked = false;
    std::string ignored; // a broken one shows its error in the list
    if (readReportFiles(path, files, repacked, ignored))
        for (const ZipEntry& f : files)
            if (f.name == "crash.txt") out.kind = Kind::Crash;
    return true;
}

std::string Report::value(const std::string& key) const {
    for (const auto& [k, v] : info)
        if (k == key) return v;
    return {};
}

std::string Report::summaryText() const {
    std::string s = (header.empty() ? std::string(kindName(entry.kind)) : header) + ": " + entry.path + "\n";
    for (const auto& [k, v] : info) s += k + " = " + v + "\n";
    if (recording.valid)
        s += "recording = " + std::to_string(recording.players) + " player(s), " + std::to_string(recording.ticks) + " tick(s)\n";
    if (!dumps.empty()) s += "\n" + desyncText(desync);
    if (!crash.empty()) s += "\n" + crash.substr(0, crash.find("\nstack:")) + "\n";
    if (!stack.frames.empty()) s += "\ncall stack:\n" + stackText(stack);
    return s;
}

bool loadReport(const Entry& entry, Report& out) {
    out = Report{};
    out.entry = entry;
    out.loaded = true;
    if (entry.kind == Kind::Replay) {
        std::vector<uint8_t> bytes;
        if (!readBytes(entry.path, bytes)) {
            out.error = "cannot open " + entry.path;
            return false;
        }
        out.recording = readRecording(bytes);
        if (!out.recording.valid) out.error = out.recording.error;
        return out.recording.valid;
    }
    if (entry.kind == Kind::Desync) {
        for (const std::string& part : entry.parts) {
            DesyncDump d;
            if (readDesyncDump(part, d, out.error)) out.dumps.push_back(std::move(d));
        }
        if (out.dumps.empty()) return false;
        out.error.clear(); // one that can't be read leaves the others
        std::stable_sort(out.dumps.begin(), out.dumps.end(), [](const DesyncDump& a, const DesyncDump& b) { return a.player < b.player; });
        out.desync = compareDumps(out.dumps);
        const uint32_t tick = out.desync.tick >= 0 ? static_cast<uint32_t>(out.desync.tick) : out.dumps[0].tick;
        std::string players;
        for (const DesyncDump& d : out.dumps) players += (players.empty() ? "" : ", ") + std::to_string(d.player);
        out.info = {{"tick", std::to_string(tick)}, {"dumps of players", players}, {"seed", std::to_string(out.dumps[0].seed)}, {"content", out.dumps[0].content}};
        const std::string field = firstField(out.desync);
        out.desyncSite = (field.empty() ? std::string("desync") : field) + " at tick " + std::to_string(tick);
        return true;
    }
    std::vector<ZipEntry> files;
    std::vector<uint8_t> dump;
    if (!readReportFiles(entry.path, files, out.repacked, out.error)) return false;
    for (ZipEntry& f : files) {
        if (f.name == "info.txt") {
            for (const std::string& line : mkcontract::splitLines(text(f.data))) {
                const std::string t = mkcontract::trim(line);
                if (t.empty()) continue;
                if (t[0] == '#') {
                    if (out.header.empty()) out.header = mkcontract::trim(t.substr(1));
                    continue;
                }
                const size_t eq = t.find('=');
                if (eq == std::string::npos) continue;
                out.info.emplace_back(mkcontract::trim(t.substr(0, eq)), mkcontract::trim(t.substr(eq + 1)));
            }
        } else if (f.name == "log.txt") {
            out.log = text(f.data);
        } else if (f.name == "crash.txt") {
            out.crash = text(f.data);
            out.entry.kind = Kind::Crash; // a loose zip in a shared folder doesn't say so by its folder
        } else if (f.name == "screenshot.png") {
            out.screenshot = std::move(f.data);
            out.hasScreenshot = true;
        } else if (f.name == "crash.dmp") {
            out.hasDump = true;
            out.dumpBytes = f.data.size();
            dump = std::move(f.data);
        } else if (f.name == "replay.rec") {
            out.recording = readRecording(f.data);
        }
    }
    if (out.entry.kind == Kind::Crash) findCrashSite(out, dump);
    return true;
}

void resolveCrash(Report& r, const SymbolSource& symbols) {
    if (r.stack.build.empty() || r.stack.frames.empty()) return; // an older engine, or a tool's report
    resolveStack(symbols, r.stack, r.stackProblem);
    siteFromStack(r);
}

bool dumpForDebugger(const Report& report, const SymbolSource& symbols, std::string& path, std::string& error) {
    std::vector<ZipEntry> files;
    bool repacked = false;
    if (!readReportFiles(report.entry.path, files, repacked, error)) return false;
    const auto dump = std::find_if(files.begin(), files.end(), [](const ZipEntry& f) { return f.name == "crash.dmp"; });
    if (dump == files.end()) {
        error = "the report has no crash.dmp";
        return false;
    }
    std::error_code ec;
    const fs::path folder = fs::temp_directory_path(ec) / "mkqa" / mkcontract::pathOf(report.entry.name);
    path = mkcontract::utf8Of(folder / mkcontract::pathOf(report.entry.name + ".dmp"));
    if (ec || !mkcontract::writeFile(path, std::string_view(reinterpret_cast<const char*>(dump->data.data()), dump->data.size()))) {
        error = "cannot write " + path;
        return false;
    }
    const std::string program = findSymbols(symbols, report.stack.module, report.stack.build);
    if (program.empty()) return true; // the debugger opens it without names
    const fs::path exe = mkcontract::pathOf(program);
    fs::path pdb = exe;
    pdb.replace_extension(".pdb");
    for (const fs::path& f : {exe, pdb}) fs::copy_file(f, folder / f.filename(), fs::copy_options::update_existing, ec);
    return true;
}

std::vector<Report> keepLoaded(const std::vector<Entry>& entries, std::vector<Report>&& old) {
    std::unordered_map<std::string, size_t> byPath;
    for (size_t i = 0; i < old.size(); ++i)
        if (old[i].loaded) byPath.emplace(old[i].entry.path, i);
    std::vector<Report> out;
    out.reserve(entries.size());
    for (const Entry& e : entries) {
        const auto it = byPath.find(e.path);
        if (it != byPath.end() && old[it->second].entry.bytes == e.bytes) out.push_back(std::move(old[it->second]));
        else out.emplace_back().entry = e;
    }
    return out;
}

// Minidump layout: minidumpapiset.h MINIDUMP_HEADER, _DIRECTORY, _EXCEPTION_STREAM, _MODULE (108 bytes), _STRING
bool readDumpSite(const std::vector<uint8_t>& dump, DumpSite& out) {
    out = DumpSite{};
    const auto at = [&](uint64_t p, int bytes) { return p + static_cast<uint64_t>(bytes) <= dump.size() ? get(&dump[static_cast<size_t>(p)], bytes) : 0; };
    if (dump.size() < 32 || at(0, 4) != 0x504D444Du) return false; // "MDMP"
    uint64_t exception = 0, modules = 0;
    const uint64_t streams = std::min<uint64_t>(at(8, 4), 1000), directory = at(12, 4);
    for (uint64_t i = 0; i < streams; ++i) {
        const uint64_t type = at(directory + i * 12, 4), where = at(directory + i * 12 + 8, 4);
        if (type == 6) exception = where;
        if (type == 4) modules = where;
    }
    if (!exception || exception + 32 > dump.size()) return false;
    out.code = static_cast<uint32_t>(at(exception + 8, 4));
    const uint64_t address = at(exception + 24, 8);
    const uint64_t count = modules ? std::min<uint64_t>(at(modules, 4), 10000) : 0;
    for (uint64_t i = 0; i < count; ++i) {
        const uint64_t m = modules + 4 + i * 108, base = at(m, 8), size = at(m + 8, 4);
        if (address < base || address - base >= size) continue;
        out.offset = address - base;
        out.stamp = static_cast<uint32_t>(at(m + 16, 4));
        const uint64_t name = at(m + 20, 4), length = std::min<uint64_t>(at(name, 4), 2048);
        for (uint64_t k = 0; k + 1 < length; k += 2) { // UTF-16; the comparison and the file name need ASCII only
            const uint64_t c = at(name + 4 + k, 2);
            out.module += c > 0 && c < 128 ? static_cast<char>(c) : '?';
        }
        break;
    }
    return true;
}

std::vector<size_t> sameCrash(const std::vector<Report>& reports, size_t index) {
    std::vector<size_t> out;
    for (size_t i = 0; i < reports.size(); ++i)
        if (i == index || (!reports[index].crashKey.empty() && reports[i].crashKey == reports[index].crashKey)) out.push_back(i);
    return out;
}

std::vector<CrashGroup> crashGroups(const std::vector<Report>& reports) {
    std::vector<CrashGroup> out(reports.size());
    std::unordered_map<std::string, CrashGroup> byKey;
    for (size_t i = 0; i < reports.size(); ++i) {
        if (reports[i].crashKey.empty()) continue;
        const auto [it, first] = byKey.try_emplace(reports[i].crashKey, CrashGroup{i, 1});
        if (!first) ++it->second.count;
    }
    for (size_t i = 0; i < reports.size(); ++i) {
        const auto it = reports[i].crashKey.empty() ? byKey.end() : byKey.find(reports[i].crashKey);
        out[i] = it == byKey.end() ? CrashGroup{i, 1} : it->second;
    }
    return out;
}

bool readProject(const std::string& directory, Project& out) {
    out = Project{};
    mkcontract::ProjectInfo info;
    mkcontract::readProject(directory, info); // false also without a name, which is a project here (the game is "MealKitGame")
    out.directory = info.directory;
    const std::string file = mkcontract::joinPath(out.directory, mkcontract::kProjectFile);
    if (!mkcontract::pathExists(file)) return false;
    out.name = info.name;
    out.engine = info.engine.empty() ? mkcontract::projectEngine(info) : info.engine;
    if (out.engine.empty()) out.engine = out.directory;
    const std::string rate = mkcontract::readKey(file, "tickRate");
    if (!rate.empty()) out.tickRate = static_cast<uint32_t>(std::strtoul(rate.c_str(), nullptr, 10));
    if (out.tickRate == 0) out.tickRate = 30;
    out.valid = true;
    return true;
}

std::string gameFolder(const std::string& name) {
    const std::string overridden = environment("MEALKIT_GAME_DIR");
    if (!overridden.empty()) return overridden;
#if defined(_WIN32)
    std::string base = environment("LOCALAPPDATA");
#else
    const std::string home = environment("HOME");
#if defined(__APPLE__)
    std::string base = home.empty() ? std::string() : home + "/Library/Application Support";
#else
    std::string base = environment("XDG_DATA_HOME");
    if (base.empty() && !home.empty()) base = home + "/.local/share";
#endif
#endif
    if (base.empty()) return {};
    return mkcontract::joinPath(base, name.empty() ? std::string("MealKitGame") : name);
}

std::string resolveFile(const Project& project, const std::string& file) {
    const fs::path p = mkcontract::pathOf(file);
    std::error_code ec;
    if (!file.empty() && !p.is_absolute() && project.valid)
        for (const fs::path& base : {mkcontract::pathOf(project.directory) / "assets", mkcontract::pathOf(project.directory)})
            if (fs::is_regular_file(base / p, ec)) return mkcontract::utf8Of((base / p).lexically_normal().make_preferred());
    if (file.empty() || !fs::is_regular_file(p, ec)) return {};
    return mkcontract::utf8Of(fs::absolute(p, ec).lexically_normal().make_preferred());
}

std::string projectAbove(const std::string& file) {
    std::error_code ec;
    for (fs::path p = fs::absolute(mkcontract::pathOf(file), ec).lexically_normal(); p.has_parent_path() && p != p.parent_path();) {
        p = p.parent_path();
        if (fs::is_regular_file(p / mkcontract::kProjectFile, ec)) return mkcontract::utf8Of(p);
    }
    return {};
}

std::string editorExe(const std::string& engineDirectory) {
    return mkcontract::engineEditor(engineDirectory); // under its new or old name
}

bool editorFile(const Report& report, std::string& path, std::string& error) {
    path = report.entry.path;
    if (!report.repacked) return true;
    std::vector<ZipEntry> files, wanted;
    bool repacked = false;
    if (!readReportFiles(report.entry.path, files, repacked, error)) return false;
    for (ZipEntry& f : files)
        if (f.name == "info.txt" || f.name == "replay.rec") wanted.push_back(std::move(f));
    std::error_code ec;
    path = mkcontract::utf8Of(fs::temp_directory_path(ec) / "mkqa" / mkcontract::pathOf(report.entry.name + ".zip"));
    if (!ec && mkcontract::writeFile(path, storedZip(wanted))) return true;
    error = "cannot write " + path;
    return false;
}

std::vector<std::string> editorReplayArgs(const std::string& editor, const Project& project, const std::string& file, uint32_t tick) {
    std::vector<std::string> args = {editor, "--project", project.directory, "--replay", file};
    if (tick) args.push_back("--replay-tick"), args.push_back(std::to_string(tick));
    return args;
}

std::string engineVersion(const Project& project) {
    std::string version;
    mkcontract::readFile(mkcontract::joinPath(project.engine, "VERSION"), version);
    return mkcontract::trim(version);
}
bool opensAtTick(const Project& project) { return compareVersions(engineVersion(project), "0.9.75") >= 0; }

size_t recordingOf(const std::vector<Report>& reports, const Report& desync) {
    if (desync.dumps.empty()) return std::string::npos;
    const uint32_t tick = static_cast<uint32_t>(std::strtoul(desync.value("tick").c_str(), nullptr, 10));
    for (size_t i = 0; i < reports.size(); ++i) // newest first
        if (reports[i].recording.valid && reports[i].recording.seed == desync.dumps[0].seed && reports[i].recording.ticks > tick) return i;
    return std::string::npos;
}

} // namespace mkqa
