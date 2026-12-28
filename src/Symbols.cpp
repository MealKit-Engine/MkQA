#include "mkqa/Symbols.h"

#include <mkcontract/Files.h>
#include <mkcontract/Text.h>
#include <mkcontract/User.h>
#include <mkkit/Jobs.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <system_error>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <dbghelp.h>
#endif

namespace fs = std::filesystem;

namespace mkqa {
namespace {

constexpr size_t kKeyFrames = 3; // of the game that make a crash the same one

bool startsWith(const std::string& s, const char* prefix) { return s.rfind(prefix, 0) == 0; }

std::string baseName(const std::string& path) { return path.substr(path.find_last_of("\\/") + 1); } // a report may come from another system

std::string hexText(uint64_t v) {
    char s[24];
    std::snprintf(s, sizeof(s), "%llx", static_cast<unsigned long long>(v));
    return s;
}

// Reads parts of a file; everything outside it reads as 0
class Bytes {
public:
    explicit Bytes(const std::string& path) : m_in(mkcontract::pathOf(path), std::ios::binary) {}
    std::vector<uint8_t> read(uint64_t at, size_t size) {
        std::vector<uint8_t> out(size);
        m_in.clear();
        if (at > (uint64_t(1) << 62) || !m_in.seekg(static_cast<std::streamoff>(at))) return out;
        m_in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(size));
        return out;
    }
    uint64_t number(uint64_t at, int bytes) {
        const std::vector<uint8_t> b = read(at, static_cast<size_t>(bytes));
        uint64_t v = 0;
        for (int i = 0; i < bytes; ++i) v |= uint64_t(b[static_cast<size_t>(i)]) << (8 * i);
        return v;
    }
    explicit operator bool() const { return m_in.is_open(); }

private:
    std::ifstream m_in;
};

std::string hexBytes(const std::vector<uint8_t>& bytes) {
    std::string out;
    char s[3];
    for (const uint8_t b : bytes) std::snprintf(s, sizeof(s), "%02x", b), out += s;
    return out;
}

constexpr uint64_t kElf = 0x464c457f, kMachO = 0xfeedfacf;

std::string elfBuildId(Bytes& f) {
    const uint64_t headers = f.number(32, 8), size = f.number(54, 2), count = f.number(56, 2);
    for (uint64_t i = 0; i < count; ++i) {
        const uint64_t h = headers + i * size;
        if (f.number(h, 4) != 4) continue; // PT_NOTE
        uint64_t p = f.number(h + 8, 8);
        for (const uint64_t end = p + std::min<uint64_t>(f.number(h + 32, 8), 65536); p + 12 <= end;) {
            const uint64_t name = f.number(p, 4), data = f.number(p + 4, 4), type = f.number(p + 8, 4);
            const uint64_t at = p + 12 + ((name + 3) & ~uint64_t(3));
            if (type == 3 && name == 4 && f.number(p + 12, 4) == 0x554e47 && data <= 64) return hexBytes(f.read(at, static_cast<size_t>(data))); // "GNU"
            p = at + ((data + 3) & ~uint64_t(3));
        }
    }
    return {};
}

std::string peBuildId(Bytes& f) {
    const uint64_t pe = f.number(60, 4);
    if (f.number(pe, 4) != 0x4550) return {};
    const uint64_t sections = f.number(pe + 6, 2), optional = pe + 24, table = optional + f.number(pe + 20, 2);
    const uint64_t directories = optional + (f.number(optional, 2) == 0x20b ? 112 : 96);
    const uint64_t address = f.number(directories + 6 * 8, 4), size = f.number(directories + 6 * 8 + 4, 4);
    for (uint64_t i = 0; address && i < sections; ++i) {
        const uint64_t s = table + i * 40, start = f.number(s + 12, 4), length = f.number(s + 16, 4);
        if (address < start || address >= start + length) continue;
        const uint64_t debug = f.number(s + 20, 4) + (address - start);
        for (uint64_t k = 0; k < std::min<uint64_t>(size / 28, 32); ++k) {
            if (f.number(debug + k * 28 + 12, 4) != 2) continue; // CodeView
            const uint64_t cv = f.number(debug + k * 28 + 24, 4);
            if (f.number(cv, 4) != 0x53445352) continue; // "RSDS"
            char s1[48];
            std::snprintf(s1, sizeof(s1), "%08x%04x%04x", static_cast<unsigned>(f.number(cv + 4, 4)), static_cast<unsigned>(f.number(cv + 8, 2)), static_cast<unsigned>(f.number(cv + 10, 2)));
            return s1 + hexBytes(f.read(cv + 12, 8)) + hexText(f.number(cv + 20, 4));
        }
    }
    return {};
}

std::string machBuildId(Bytes& f) {
    uint64_t p = 32;
    for (uint64_t i = 0, count = std::min<uint64_t>(f.number(16, 4), 1000); i < count; ++i) {
        if (f.number(p, 4) == 0x1b) return hexBytes(f.read(p + 8, 16)); // LC_UUID
        p += f.number(p + 4, 4);
    }
    return {};
}

// The address the file was linked for: a report counts from the start of the module, the symbolizers take the file's own addresses
uint64_t linkedAt(const std::string& path) {
    Bytes f(path);
    if (f.number(0, 4) == kMachO) return 0x100000000ull;
    if (f.number(0, 4) != kElf) return 0; // PE: asked for with relative addresses
    const uint64_t headers = f.number(32, 8), size = f.number(54, 2), count = f.number(56, 2);
    uint64_t first = UINT64_MAX;
    for (uint64_t i = 0; i < count; ++i) {
        const uint64_t h = headers + i * size;
        if (f.number(h, 4) == 1) first = std::min(first, f.number(h + 16, 8) & ~uint64_t(0xfff)); // PT_LOAD: its address, on a page
    }
    return first == UINT64_MAX ? 0 : first;
}

// Cached names: "<offset>\t<function>\t<file>\t<line>", the inlined functions of an offset first
std::string cacheFile(const SymbolSource& source, const CrashStack& stack) {
    return source.cache.empty() || stack.build.empty() ? std::string() : mkcontract::joinPath(source.cache, stack.build + ".txt");
}

using Places = std::map<uint64_t, std::vector<CodePlace>>;

Places readCache(const std::string& path) {
    Places out;
    std::string text;
    if (path.empty() || !mkcontract::readFile(path, text)) return out;
    for (const std::string& line : mkcontract::splitLines(text)) {
        std::vector<std::string> parts(1);
        for (const char c : line)
            if (c == '\t') parts.emplace_back();
            else parts.back() += c;
        if (parts.size() == 4) out[std::strtoull(parts[0].c_str(), nullptr, 16)].push_back({parts[1], parts[2], static_cast<uint32_t>(std::strtoul(parts[3].c_str(), nullptr, 10))});
    }
    return out;
}

void writeCache(const std::string& path, const Places& places) {
    if (path.empty()) return;
    std::string text;
    for (const auto& [offset, list] : places)
        for (const CodePlace& p : list) text += hexText(offset) + "\t" + p.function + "\t" + p.file + "\t" + std::to_string(p.line) + "\n";
    mkcontract::writeFile(path, text); // without it the names are looked up again
}

#if defined(_WIN32)

std::string narrow(const wchar_t* s) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, nullptr, 0, nullptr, nullptr);
    std::string out(n > 1 ? static_cast<size_t>(n - 1) : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, s, -1, out.data(), n, nullptr, nullptr);
    return out;
}

// dbghelp.dll is part of Windows and reads the PDB beside the program. One thread at a time may use it
bool lookUpWindows(const std::string& file, const std::vector<uint64_t>& offsets, std::vector<std::vector<CodePlace>>& out, std::string& problem) {
    static std::mutex mutex;
    std::lock_guard<std::mutex> lock(mutex);
    problem = "dbghelp.dll can't read the symbols";
    const HMODULE library = LoadLibraryW(L"dbghelp.dll");
    if (!library) return false;
    const auto function = [&](auto*& f, const char* name) { f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(reinterpret_cast<void*>(GetProcAddress(library, name))); return f != nullptr; };
    decltype(&SymInitializeW) initialize;
    decltype(&SymCleanup) cleanup;
    decltype(&SymSetOptions) setOptions;
    decltype(&SymLoadModuleExW) load;
    decltype(&SymFromAddrW) fromAddress;
    decltype(&SymGetLineFromAddrW64) lineOf;
    if (!function(initialize, "SymInitializeW") || !function(cleanup, "SymCleanup") || !function(setOptions, "SymSetOptions") || !function(load, "SymLoadModuleExW") ||
        !function(fromAddress, "SymFromAddrW") || !function(lineOf, "SymGetLineFromAddrW64"))
        return false;
    static int session; // only its address counts: a name for this use, no process
    const HANDLE process = &session;
    setOptions(SYMOPT_UNDNAME | SYMOPT_LOAD_LINES | SYMOPT_FAIL_CRITICAL_ERRORS | SYMOPT_NO_PROMPTS);
    const fs::path path = mkcontract::pathOf(file);
    if (!initialize(process, path.parent_path().c_str(), FALSE)) return false;
    constexpr DWORD64 kBase = 0x10000000;
    std::error_code ec;
    const DWORD64 base = load(process, nullptr, path.c_str(), nullptr, kBase, static_cast<DWORD>(fs::file_size(path, ec)), nullptr, 0);
    bool any = false;
    for (size_t i = 0; base && i < offsets.size(); ++i) {
        alignas(SYMBOL_INFOW) char room[sizeof(SYMBOL_INFOW) + 1024 * sizeof(wchar_t)] = {};
        SYMBOL_INFOW* symbol = reinterpret_cast<SYMBOL_INFOW*>(room);
        symbol->SizeOfStruct = sizeof(SYMBOL_INFOW);
        symbol->MaxNameLen = 1023;
        DWORD64 into = 0;
        if (!fromAddress(process, base + offsets[i], &into, symbol)) continue;
        CodePlace place;
        place.function = plainFunction(narrow(symbol->Name));
        IMAGEHLP_LINEW64 line{};
        line.SizeOfStruct = sizeof(line);
        DWORD column = 0;
        if (lineOf(process, base + offsets[i], &column, &line)) place.file = narrow(line.FileName), place.line = line.LineNumber;
        out[i].push_back(std::move(place));
        any = true;
    }
    cleanup(process);
    if (any) problem.clear();
    return any;
}

#endif

bool lookUp(const std::string& file, const std::vector<uint64_t>& offsets, std::vector<std::vector<CodePlace>>& out, std::string& problem) {
    out.assign(offsets.size(), {});
    Bytes f(file);
    const bool windowsFile = f.number(0, 2) == 0x5a4d;
#if defined(_WIN32)
    if (windowsFile) return lookUpWindows(file, offsets, out, problem);
#endif
    const uint64_t base = linkedAt(file);
    const auto addresses = [&](std::vector<std::string> args) {
        for (const uint64_t offset : offsets) args.push_back("0x" + hexText(base + offset));
        return args;
    };
    const auto known = [&] { return std::any_of(out.begin(), out.end(), [](const auto& places) { return !places.empty(); }); };
    mkkit::RunOptions options;
    options.stop = mkkit::StopMode::Kill;
    options.timeoutSeconds = 60;
#if defined(__APPLE__)
    if (!windowsFile) {
        const mkkit::RunResult r = mkkit::runProgram(addresses({"atos", "-i", "-o", file, "-l", "0x" + hexText(base)}), options);
        if (r.exitCode == 0) out = parseAtos(r.output, offsets.size());
        if (known()) return true;
    }
#else
    if (!windowsFile) {
        const mkkit::RunResult r = mkkit::runProgram(addresses({"addr2line", "-a", "-f", "-i", "-C", "-e", file}), options);
        if (r.exitCode == 0) out = parseAddr2line(r.output, offsets.size());
        if (known()) return true;
    }
#endif
    std::vector<std::string> args = {"llvm-symbolizer", "--output-style=GNU", "-a", "-f", "-i", "-C", "--obj=" + file};
    if (windowsFile) args.push_back("--relative-address");
    const mkkit::RunResult r = mkkit::runProgram(addresses(args), options);
    if (r.exitCode == 0) out = parseAddr2line(r.output, offsets.size());
    if (known()) return true;
    problem = r.exitCode == 0 ? "no function names in " + file : windowsFile ? "llvm-symbolizer (LLVM) reads a Windows build's symbols here: install it" : "install binutils (addr2line) or LLVM (llvm-symbolizer)";
    return false;
}

// The way from a failed check to the end of the program, the same for every one of them: the C runtime's part of an abort and the
// engine's own (platform/System.cpp, core/Log.cpp). The frame that matters is the one that called it
bool endsProgram(const std::string& function) {
    static const char* const names[] = {"abort", "raise", "terminate", "std::terminate", "__cxxabiv1::__terminate", "__cxa_throw", "_CxxThrowException", "__verbose_terminate_handler",
                                        "__gnu_cxx::__verbose_terminate_handler", "_purecall", "_invalid_parameter", "_invalid_parameter_noinfo", "_invalid_parameter_noinfo_noreturn",
                                        "_invoke_watson", "RaiseException", "__assert_fail", "mealkit::assertFailed", "mealkit::log::assertFailed"};
    if (std::any_of(std::begin(names), std::end(names), [&](const char* n) { return function == n; })) return true;
    for (const char* own : {"::raiseAbort", "::onAbortSignal", "::onInvalidParameter"})
        if (function.size() > std::strlen(own) && function.compare(function.size() - std::strlen(own), std::string::npos, own) == 0) return true;
    return startsWith(function, "__scrt_") || startsWith(function, "__acrt_") || startsWith(function, "__crt");
}

} // namespace

std::string plainFunction(std::string name) {
    for (size_t at; (at = name.find("`anonymous namespace'")) != std::string::npos;) name.replace(at, 21, "(anonymous namespace)");
    for (size_t at; (at = name.find("`anonymous-namespace'")) != std::string::npos;) name.replace(at, 21, "(anonymous namespace)");
    if (const size_t clone = name.find(" [clone "); clone != std::string::npos) name.erase(clone);
    // The parameters start at the last "(" outside <> that isn't "(anonymous namespace)" or "operator()"; a lambda's own "(" sits in {}
    int depth = 0;
    for (size_t i = 0; i < name.size(); ++i) {
        const char c = name[i];
        if (i >= 8 && name.compare(i - 8, 8, "operator") == 0) { // operator<, operator(), operator->
            while (i < name.size() && std::strchr("<>=!()-*+/&|^%~[]", name[i]) && !(name[i] == '(' && name.compare(i, 2, "()") != 0)) i += name.compare(i, 2, "()") == 0 ? 2 : 1;
            if (i >= name.size()) break;
            if (name[i] == '(' && depth == 0) return name.substr(0, i);
            --i;
            continue;
        }
        if (c == '<' || c == '{') ++depth;
        if (c == '>' || c == '}') --depth;
        if (c != '(' || depth > 0) continue;
        if (name.compare(i, 21, "(anonymous namespace)") == 0) {
            i += 20;
            continue;
        }
        const size_t close = name.find("::", i); // "f(int)::{lambda(float)#1}::operator()": goes on after the parameters
        if (close != std::string::npos && name[close - 1] == ')') {
            name.erase(i, close - i);
            --i;
            continue;
        }
        name.erase(i);
        break;
    }
    return mkcontract::trim(name);
}

CrashStack parseStack(const std::string& text) {
    CrashStack out;
    bool stack = false;
    const std::vector<std::string> lines = mkcontract::splitLines(text);
    for (const std::string& line : lines) {
        if (!stack) {
            const size_t eq = line.find('=');
            const std::string key = mkcontract::trim(line.substr(0, eq));
            if (line == "stack:") stack = true;
            else if (eq != std::string::npos && key == "module") out.module = mkcontract::trim(line.substr(eq + 1));
            else if (eq != std::string::npos && key == "build") out.build = mkcontract::trim(line.substr(eq + 1));
            else if (eq != std::string::npos && key == "place" && out.module.empty()) { // MkKit: "MkQA+0x1234"
                const std::string place = mkcontract::trim(line.substr(eq + 1));
                out.module = place.substr(0, place.rfind("+0x"));
            }
            continue;
        }
        StackFrame f;
        const size_t open = line.find('('), plus = line.rfind("+0x");
        if (line.find(" [0x") != std::string::npos && open != std::string::npos) { // backtrace_symbols on Linux: "/usr/bin/MkQA(name+0x12) [0x55d0]"
            f.module = baseName(line.substr(0, open));
            const size_t sign = line.find("+0x", open);
            const std::string name = sign == std::string::npos ? std::string() : line.substr(open + 1, sign - open - 1);
            if (sign != std::string::npos && name.empty()) f.offset = std::strtoull(line.c_str() + sign + 3, nullptr, 16);
            if (!name.empty()) f.places.push_back({name, "", 0});
        } else if (plus != std::string::npos && line.find(' ') == std::string::npos) {
            f.module = line.substr(0, plus);
            f.offset = std::strtoull(line.c_str() + plus + 3, nullptr, 16);
        } else if (plus != std::string::npos) { // a program with a space in its name
            f.module = line.substr(0, plus);
            f.offset = std::strtoull(line.c_str() + plus + 3, nullptr, 16);
        } else { // backtrace_symbols on macOS: "3   MkQA   0x0000000104 name + 12"
            const std::vector<std::string> words = mkcontract::splitWords(line);
            if (words.size() < 4 || !startsWith(words[2], "0x")) continue;
            f.module = words[1];
            f.places.push_back({words[3], "", 0});
        }
        f.own = !out.module.empty() && f.module == out.module;
        out.frames.push_back(std::move(f));
    }
    return out;
}

std::string fileBuildId(const std::string& path) {
    Bytes f(path);
    if (!f) return {};
    const uint64_t magic = f.number(0, 4);
    if (magic == kElf) return elfBuildId(f);
    if (magic == kMachO) return machBuildId(f);
    return (magic & 0xffff) == 0x5a4d ? peBuildId(f) : std::string(); // "MZ"
}

SymbolSource symbolSource(const std::string& buildRoot, std::vector<std::string> folders) {
    const std::string user = mkcontract::userDirectory();
    return {buildRoot, std::move(folders), user.empty() ? std::string() : mkcontract::joinPath(mkcontract::joinPath(user, "mkqa"), "symbols")};
}

std::string findSymbols(const SymbolSource& source, const std::string& module, const std::string& build) {
    if (module.empty() || build.empty() || module.find_first_of("/\\") != std::string::npos || build.find_first_not_of("0123456789abcdef") != std::string::npos) return {};
    std::vector<fs::path> stores;
    if (!source.buildRoot.empty()) stores.push_back(mkcontract::pathOf(source.buildRoot) / "build" / "symbols");
    for (const std::string& folder : source.folders) stores.push_back(mkcontract::pathOf(folder));
    std::error_code ec;
    const fs::path name = mkcontract::pathOf(module);
    for (const fs::path& store : stores) {
        const fs::path folder = store / build;
        const fs::path dsym = folder / mkcontract::pathOf(module + ".dSYM") / "Contents" / "Resources" / "DWARF" / name;
        for (const fs::path& file : {folder / mkcontract::pathOf(module + ".debug"), dsym, folder / name})
            if (fs::is_regular_file(file, ec)) return mkcontract::utf8Of(file);
    }
    if (source.buildRoot.empty()) return {};
    // What is built now: build/<os>/<config>/bin, or build/<config>/bin of older engines
    const fs::path trees = mkcontract::pathOf(source.buildRoot) / "build";
    const auto inTree = [&](const fs::path& tree) -> std::string {
        const fs::path file = tree / "bin" / name;
        if (!fs::is_regular_file(file, ec) || fileBuildId(mkcontract::utf8Of(file)) != build) return {};
        const fs::path debug = tree / "bin" / mkcontract::pathOf(module + ".debug");
        return mkcontract::utf8Of(fs::is_regular_file(debug, ec) ? debug : file);
    };
    for (fs::directory_iterator os(trees, ec), end; !ec && os != end; os.increment(ec)) {
        std::error_code inner;
        if (!os->is_directory(inner)) continue;
        if (std::string found = inTree(os->path()); !found.empty()) return found;
        for (fs::directory_iterator config(os->path(), inner); !inner && config != end; config.increment(inner))
            if (std::string found = inTree(config->path()); !found.empty()) return found;
    }
    return {};
}

bool resolveStack(const SymbolSource& source, CrashStack& stack, std::string& problem) {
    problem.clear();
    const std::string cache = cacheFile(source, stack);
    Places places = readCache(cache);
    std::vector<uint64_t> missing;
    for (const StackFrame& f : stack.frames)
        if (f.own && f.places.empty() && f.offset && !places.count(f.offset) && std::find(missing.begin(), missing.end(), f.offset) == missing.end()) missing.push_back(f.offset);
    if (!missing.empty()) {
        const std::string file = findSymbols(source, stack.module, stack.build);
        std::vector<std::vector<CodePlace>> found;
        if (stack.build.empty()) problem = "the report doesn't name its build";
        else if (file.empty()) problem = "no symbols of build " + stack.build;
        else if (lookUp(file, missing, found, problem)) {
            for (size_t i = 0; i < missing.size(); ++i)
                if (!found[i].empty()) places[missing[i]] = std::move(found[i]);
            writeCache(cache, places);
        }
    }
    for (StackFrame& f : stack.frames)
        if (const auto it = f.own ? places.find(f.offset) : places.end(); it != places.end() && f.places.empty()) f.places = it->second;
    return problem.empty();
}

// The engine's release builds name sources from the build root, with the build folder in front: "./build/linux/Export/./modules/x.cpp"
static std::string sourceFile(const std::string& path) {
    const size_t at = path.rfind("/./");
    return at == std::string::npos ? path : path.substr(at + 3);
}

std::vector<std::vector<CodePlace>> parseAddr2line(const std::string& output, size_t count) {
    std::vector<std::vector<CodePlace>> out;
    std::string function;
    bool second = false; // of the two lines of a place
    size_t start = 0;
    while (start < output.size()) {
        size_t end = output.find('\n', start);
        if (end == std::string::npos) end = output.size();
        const std::string line = mkcontract::trim(output.substr(start, end - start));
        start = end + 1;
        if (line.empty()) continue;
        if (!second && startsWith(line, "0x") && line.find_first_not_of("0123456789abcdefx") == std::string::npos) {
            out.emplace_back();
            continue;
        }
        if (out.empty()) continue;
        if (!second) {
            function = line;
            second = true;
            continue;
        }
        second = false;
        CodePlace p;
        p.function = function == "??" ? std::string() : plainFunction(function);
        std::string at = line.substr(0, line.find(" (discriminator"));
        const size_t colon = at.rfind(':');
        if (colon != std::string::npos && !startsWith(at, "??")) p.file = sourceFile(at.substr(0, colon)), p.line = static_cast<uint32_t>(std::strtoul(at.c_str() + colon + 1, nullptr, 10));
        if (!p.function.empty()) out.back().push_back(std::move(p));
    }
    out.resize(count);
    return out;
}

std::vector<std::vector<CodePlace>> parseAtos(const std::string& output, size_t count) {
    // "World::step(float) (in game) (World.cpp:120)", innermost first with -i, groups separated by empty lines
    std::vector<std::vector<CodePlace>> out(count);
    size_t at = 0, start = 0;
    while (start <= output.size() && at < count) {
        size_t end = output.find('\n', start);
        if (end == std::string::npos) end = output.size();
        const std::string line = mkcontract::trim(output.substr(start, end - start));
        start = end + 1;
        if (line.empty()) {
            at += !out[at].empty();
            continue;
        }
        const size_t in = line.rfind(" (in ");
        if (in == std::string::npos) {
            out[at].push_back({});
            continue;
        }
        CodePlace p;
        p.function = plainFunction(line.substr(0, in));
        const size_t open = line.rfind(" ("), colon = line.rfind(':');
        if (open > in && colon != std::string::npos && colon > open) p.file = line.substr(open + 2, colon - open - 2), p.line = static_cast<uint32_t>(std::strtoul(line.c_str() + colon + 1, nullptr, 10));
        out[at].push_back(std::move(p));
    }
    for (auto& places : out)
        if (places.size() == 1 && places[0].function.empty()) places.clear();
    return out;
}

std::string frameText(const StackFrame& f) {
    if (f.places.empty()) return f.module + "+0x" + hexText(f.offset);
    const CodePlace& p = f.places.front();
    return p.function + (p.file.empty() ? std::string() : " (" + baseName(p.file) + (p.line ? ":" + std::to_string(p.line) : std::string()) + ")");
}

std::string stackText(const CrashStack& stack) {
    std::string out;
    for (size_t i = 0; i < stack.frames.size(); ++i) {
        const StackFrame& f = stack.frames[i];
        const std::string number = (i < 10 ? " " : "") + std::to_string(i) + "  ";
        if (f.places.empty()) {
            out += number + f.module + "+0x" + hexText(f.offset) + "\n";
            continue;
        }
        for (size_t k = 0; k < f.places.size(); ++k) {
            const CodePlace& p = f.places[k];
            out += (k == 0 ? number : "    ") + p.function;
            if (!p.file.empty()) out += "  " + p.file + (p.line ? ":" + std::to_string(p.line) : std::string());
            if (k + 1 < f.places.size()) out += "  (inlined)";
            out += "\n";
        }
    }
    return out;
}

const StackFrame* crashFrame(const CrashStack& stack) {
    const StackFrame* first = nullptr;
    for (const StackFrame& f : stack.frames) {
        if (!f.own) continue;
        if (f.places.empty() || !endsProgram(f.places.back().function)) return &f;
        if (!first) first = &f;
    }
    return first;
}

std::string stackKey(const CrashStack& stack) {
    std::string named, offsets;
    size_t frames = 0;
    bool all = true;
    std::string before;
    for (const StackFrame& f : stack.frames) {
        if (!f.own) continue;
        const std::string function = f.places.empty() ? std::string() : f.places.back().function; // the real one: what is inlined changes
        if (!function.empty() && (function == before || (frames == 0 && endsProgram(function)))) continue; // a recursion has any number of frames
        before = function;
        all = all && !function.empty();
        named += (named.empty() ? "" : " < ") + function;
        offsets += (offsets.empty() ? "" : " < ") + hexText(f.offset);
        if (++frames == kKeyFrames) break;
    }
    if (frames == 0) return {};
    return all ? named : stack.module + " " + stack.build + " " + offsets;
}

} // namespace mkqa
