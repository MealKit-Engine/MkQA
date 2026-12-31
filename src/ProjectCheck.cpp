#include "mkqa/ProjectCheck.h"

#include "mkqa/Scenarios.h"
#include "mkqa/Tests.h"
#include "mkqa/Triage.h"

#include <mkcontract/Files.h>
#include <mkcontract/Formats.h>
#include <mkcontract/Text.h>
#include <mkcontract/Tool.h>

#include <mkkit/Jobs.h>

#include <algorithm>
#include <map>
#include <set>
#include <thread>

namespace mkqa {
namespace {

constexpr const char* kEditor = "MkEditor";
constexpr const char* kSelf = "MkQA";
constexpr const char* kGame = "The game"; // its headless build: only it knows the fields of its tuning and the systems it has
constexpr const char* kFirstEngine = "0.9.77"; // whose editor has --check-files: an older one would open its window
constexpr unsigned kTimeout = 600;             // s, of one tool over all its files

using Files = std::map<std::string, std::vector<mkcontract::Finding>>;

// The same mistake is often found from outside and by the tool: said once
void add(Files& files, const mkcontract::CheckedFile& checked) {
    std::vector<mkcontract::Finding>& to = files[checked.file];
    for (const mkcontract::Finding& f : checked.findings)
        if (std::none_of(to.begin(), to.end(), [&](const mkcontract::Finding& x) { return x.error == f.error && x.line == f.line && x.text == f.text; })) to.push_back(f);
}

// tests/*.scenario and tests/*.rec, which are this program's own
std::vector<mkcontract::CheckedFile> ownFiles(const Project& project, const std::vector<mkcontract::CheckedFile>& files) {
    std::vector<mkcontract::CheckedFile> out;
    for (const mkcontract::CheckedFile& f : files) {
        const mkcontract::Format* format = mkcontract::formatOf(f.file);
        std::string bytes;
        if (!format || std::string_view(format->tool) != kSelf || f.failed() || !mkcontract::readFile(mkcontract::joinPath(project.directory, f.file), bytes)) continue;
        if (format->binary()) {
            const Recording r = readRecording({bytes.begin(), bytes.end()});
            if (!r.valid) out.push_back({f.file, {{true, 0, r.error}}});
            else if (r.ticks == 0) out.push_back({f.file, {{false, 0, "a recording without a tick"}}});
        } else if (f.file.ends_with(".scenario")) {
            if (bytes.starts_with("\xEF\xBB\xBF")) bytes.erase(0, 3);
            std::erase(bytes, '\r'); // Windows line ends
            out.push_back({f.file, writeFindings(project, f.file.substr(f.file.find('/') + 1), bytes)});
        }
    }
    return out;
}

} // namespace

std::vector<Checker> checkersFor(const Project& project, const std::vector<mkcontract::CheckedFile>& files, const std::vector<std::string>& toolPaths) {
    std::map<std::string, size_t> wanted;
    for (const mkcontract::CheckedFile& f : files)
        if (const mkcontract::Format* format = mkcontract::formatOf(f.file); format && *format->tool) ++wanted[format->tool];
    const std::vector<mkcontract::ToolManifest> tools = mkcontract::findTools(mkcontract::toolSearchRoots(toolPaths));
    std::vector<Checker> out;
    for (const auto& [name, count] : wanted) {
        Checker c{name, {}, {}};
        const auto cant = [&, n = count](const std::string& why) { c.why = why + ", so the lines of its " + std::to_string(n) + " file(s) weren't checked"; };
        const std::vector<std::string> options = {"--check-files", "--project", project.directory};
        if (name == kEditor) {
            const std::string exe = editorExe(project.engine);
            const std::string file = mkcontract::joinPath(project.engine, "VERSION");
            std::string version;
            mkcontract::readFile(file, version);
            if (exe.empty()) cant("the project's engine has no built MkEditor");
            else if (compareVersions(mkcontract::trim(version), kFirstEngine) < 0) cant("the MkEditor of engine " + mkcontract::trim(version) + " can't check files yet (from " + kFirstEngine + " on)");
            else c.args = {exe};
        } else if (name != kSelf) {
            const auto tool = std::find_if(tools.begin(), tools.end(), [&, &n = name](const mkcontract::ToolManifest& t) { return t.name == n; });
            if (tool == tools.end()) cant(name + " isn't installed");
            else if (!tool->checks) cant(name + (tool->version.empty() ? "" : " " + tool->version) + " can't check files yet: update it with MkManager");
            else c.args = {tool->exe};
        }
        if (!c.args.empty()) c.args.insert(c.args.end(), options.begin(), options.end());
        out.push_back(std::move(c));
    }
    const auto asksGame = [](const mkcontract::CheckedFile& f) { return f.file == "assets/game.compose" || (f.file.starts_with("assets/game.") && f.file.ends_with(".tuning")); };
    if (std::any_of(files.begin(), files.end(), asksGame)) {
        Checker c{kGame, {}, {}};
        if (const std::string exe = headlessExe(project); exe.empty()) c.why = "the game isn't built (its headless program), so its tuning and game.compose weren't checked against its code";
        else c.args = {exe, "--check-files", "--project", project.directory};
        out.push_back(std::move(c));
    }
    return out;
}

ProjectCheck checkProject(const Project& project, const std::vector<std::string>& toolPaths, const std::function<bool()>& stopRequested) {
    ProjectCheck out;
    const std::vector<mkcontract::CheckedFile> formats = mkcontract::checkFormats(project.directory);
    const std::vector<Checker> checkers = checkersFor(project, formats, toolPaths);
    std::vector<mkkit::RunResult> results(checkers.size());
    std::vector<std::thread> threads; // a handful of programs, each with its own files
    for (size_t i = 0; i < checkers.size(); ++i)
        if (!checkers[i].args.empty())
            threads.emplace_back([&, i] {
                mkkit::RunOptions options;
                options.stop = mkkit::StopMode::Kill;
                options.timeoutSeconds = kTimeout;
                options.stopRequested = stopRequested;
                results[i] = mkkit::runProgram(checkers[i].args, options);
            });
    Files files;
    for (const mkcontract::CheckedFile& f : formats) add(files, f);
    for (const mkcontract::CheckedFile& f : ownFiles(project, formats)) add(files, f);
    for (std::thread& t : threads) t.join();
    std::set<std::string> seen; // by any program: MkEditor leaves the tuning to the game
    for (const mkkit::RunResult& r : results)
        for (const mkcontract::CheckedFile& f : mkcontract::parseChecked(r.output)) seen.insert(f.file);
    for (size_t i = 0; i < checkers.size(); ++i) {
        const Checker& c = checkers[i];
        if (!c.why.empty()) out.notes.push_back(c.why);
        if (c.args.empty()) continue;
        bool done = false;
        for (const mkcontract::CheckedFile& f : mkcontract::parseChecked(results[i].output, &done)) add(files, f);
        std::string missed; // kinds this version of the tool can't check yet
        size_t missedCount = 0;
        for (const mkcontract::CheckedFile& f : formats)
            if (const mkcontract::Format* format = mkcontract::formatOf(f.file); done && format && c.name == format->tool && !seen.count(f.file) && missedCount++ < 5)
                missed += (missed.empty() ? "" : ", ") + f.file;
        if (missedCount) out.notes.push_back(c.name + " doesn't check the lines of " + std::to_string(missedCount) + " file(s): " + missed + (missedCount > 5 ? ", ..." : ""));
        for (const std::string& line : mkcontract::splitLines(results[i].output))
            if (line.rfind("note: ", 0) == 0) out.notes.push_back(c.name + ": " + line.substr(6)); // splitLines trims
        if (done) continue;
        const std::string& said = results[i].output;
        if (c.name == kGame && said.find("Unknown option: --check-files") != std::string::npos) {
            out.notes.push_back("the game was built with an engine that can't check files yet, so its tuning and game.compose weren't checked against its code");
            continue;
        }
        out.failures.push_back(c.name + (results[i].timedOut ? " didn't end within " + std::to_string(kTimeout) + " seconds"
                                                             : " ended with exit code " + std::to_string(results[i].exitCode) + " before it was through") +
                               (said.empty() ? "" : ": " + mkcontract::trim(said.substr(said.size() > 300 ? said.size() - 300 : 0))));
    }
    for (auto& [file, findings] : files) {
        std::stable_sort(findings.begin(), findings.end(), [](const mkcontract::Finding& a, const mkcontract::Finding& b) { return a.line < b.line; });
        for (const mkcontract::Finding& f : findings) ++(f.error ? out.errors : out.warnings);
        out.files.push_back({file, std::move(findings)});
    }
    return out;
}

std::string checkText(const ProjectCheck& check, bool all) {
    std::string out;
    for (const mkcontract::CheckedFile& f : check.files)
        if (all || !f.findings.empty()) out += mkcontract::checkedText(f);
    for (const std::string& f : check.failures) out += "FAILED " + f + "\n";
    for (const std::string& n : check.notes) out += "note: " + n + "\n";
    return out + "CHECKED " + std::to_string(check.files.size()) + " file(s), " + std::to_string(check.errors) + " error(s), " + std::to_string(check.warnings) + " warning(s)\n";
}

} // namespace mkqa
