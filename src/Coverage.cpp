#include "mkqa/Coverage.h"

#include "mkqa/Scenarios.h"
#include "mkqa/Tests.h"

#include <mkcontract/Files.h>
#include <mkcontract/Text.h>

#include <mkkit/Jobs.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <system_error>

namespace fs = std::filesystem;

namespace mkqa {
namespace {

mkkit::RunResult tool(const std::vector<std::string>& args) {
    mkkit::RunOptions options;
    options.stop = mkkit::StopMode::Kill;
    options.timeoutSeconds = 900;
    return mkkit::runProgram(args, options);
}

// "llvm-cov" as it is installed: by itself, with the version Ubuntu puts behind it, or through Xcode. Empty: not there
std::vector<std::string> llvmTool(const std::string& name) {
    std::vector<std::vector<std::string>> tries = {{name}};
    for (int version = 22; version >= 15; --version) tries.push_back({name + "-" + std::to_string(version)});
#if defined(__APPLE__)
    tries.insert(tries.begin(), {"xcrun", name});
#endif
    for (std::vector<std::string>& t : tries) {
        std::vector<std::string> ask = t;
        ask.push_back("--version");
        if (tool(ask).exitCode == 0) return t;
    }
    return {};
}

std::string slashes(std::string s) {
    std::replace(s.begin(), s.end(), '\\', '/');
    return s;
}

} // namespace

Coverage parseLcov(const std::string& lcov, const std::string& projectDirectory) {
    Coverage out;
    std::string root = slashes(projectDirectory);
    if (!root.empty() && root.back() != '/') root += '/';
    FileCoverage now;
    for (const std::string& line : mkcontract::splitLines(lcov)) {
        if (line.rfind("SF:", 0) == 0) now = {slashes(line.substr(3)), 0, 0};
        else if (line.rfind("LF:", 0) == 0) now.lines = static_cast<uint32_t>(std::strtoul(line.c_str() + 3, nullptr, 10));
        else if (line.rfind("LH:", 0) == 0) now.hit = static_cast<uint32_t>(std::strtoul(line.c_str() + 3, nullptr, 10));
        else if (line == "end_of_record") {
            if (!now.lines || now.file.rfind(root, 0) != 0) continue;
            now.file = now.file.substr(root.size());
            if (now.file.rfind("build/", 0) == 0 || now.file.rfind("modules/", 0) == 0 || now.file.rfind("third_party/", 0) == 0) continue; // generated, or the engine's
            out.lines += now.lines, out.hit += now.hit;
            out.files.push_back(now);
        }
    }
    std::sort(out.files.begin(), out.files.end(), [](const FileCoverage& a, const FileCoverage& b) { return a.percent() != b.percent() ? a.percent() < b.percent() : a.file < b.file; });
    return out;
}

std::string coverageText(const Coverage& c) {
    std::string out;
    char line[64];
    for (const FileCoverage& f : c.files) {
        std::snprintf(line, sizeof line, "%5.1f%%  %u/%u  ", f.percent(), f.hit, f.lines);
        out += line + f.file + "\n";
    }
    std::snprintf(line, sizeof line, "%5.1f%%  %u/%u  ", c.percent(), c.hit, c.lines);
    return out + line + "lines of the game's code ran\n";
}

std::string coverageExe(const Project& project) {
#if defined(_WIN32)
    constexpr const char* exe = "_headless.exe";
#else
    constexpr const char* exe = "_headless";
#endif
    return builtFile(buildRoot(project), "Coverage", "bin/" + (project.name.empty() ? std::string("MealKitGame") : project.name) + exe);
}

std::string coverageFolder(const Project& project) { return mkcontract::joinPath(workFolder(project), "coverage"); }

bool startCoverage(const Project& project, std::string& error) {
    const fs::path raw = mkcontract::pathOf(coverageFolder(project)) / "raw";
    std::error_code ec;
    fs::remove_all(mkcontract::pathOf(coverageFolder(project)), ec);
    fs::create_directories(raw, ec);
    if (ec) {
        error = "cannot make " + mkcontract::utf8Of(raw);
        return false;
    }
    const std::string pattern = mkcontract::utf8Of(raw / "%p-%m.profraw"); // a file per process
#if defined(_WIN32)
    _putenv_s("LLVM_PROFILE_FILE", pattern.c_str());
#else
    setenv("LLVM_PROFILE_FILE", pattern.c_str(), 1);
#endif
    return true;
}

bool finishCoverage(const Project& project, const std::string& headless, Coverage& out, std::string& error) {
    const fs::path folder = mkcontract::pathOf(coverageFolder(project));
    const std::vector<std::string> profdata = llvmTool("llvm-profdata"), cov = llvmTool("llvm-cov");
    if (profdata.empty() || cov.empty()) return error = "llvm-profdata and llvm-cov aren't installed (they come with LLVM; on Ubuntu: apt install llvm)", false;
    const std::string merged = mkcontract::utf8Of(folder / "merged.profdata");
    std::vector<std::string> args = profdata;
    args.insert(args.end(), {"merge", "-sparse", "-o", merged});
    const size_t before = args.size();
    std::error_code ec;
    for (fs::directory_iterator it(folder / "raw", ec), end; !ec && it != end; it.increment(ec)) args.push_back(mkcontract::utf8Of(it->path()));
    if (args.size() == before) return error = "no run left a profile: was the game built with -Config Coverage?", false;
    mkkit::RunResult r = tool(args);
    if (r.exitCode != 0) return error = r.output, false;
    args = cov;
    args.insert(args.end(), {"export", "-format=lcov", "-instr-profile=" + merged, headless});
    r = tool(args);
    if (r.exitCode != 0) return error = r.output, false;
    out = parseLcov(r.output, project.directory);
    if (out.files.empty()) return error = "the profiles name no file of the project", false;
    mkcontract::writeFile(mkcontract::utf8Of(folder / "summary.lcov"), r.output);
    // The pages with every line marked, of the project's files only
    args = cov;
    args.insert(args.end(), {"show", "-format=html", "-output-dir=" + mkcontract::utf8Of(folder / "html"), "-instr-profile=" + merged, headless});
    for (const FileCoverage& f : out.files) args.push_back(mkcontract::utf8Of(mkcontract::pathOf(project.directory) / mkcontract::pathOf(f.file)));
    r = tool(args);
    fs::remove_all(folder / "raw", ec);
    if (r.exitCode != 0) return error = r.output, false;
    return true;
}

bool readCoverage(const Project& project, Coverage& out) {
    std::string text;
    if (!mkcontract::readFile(mkcontract::joinPath(coverageFolder(project), "summary.lcov"), text)) return false;
    out = parseLcov(text, project.directory);
    return !out.files.empty();
}

} // namespace mkqa
