#include "mkqa/Tests.h"

#include <mkcontract/Files.h>
#include <mkcontract/Text.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <system_error>

namespace fs = std::filesystem;

namespace mkqa {
namespace {

#if defined(_WIN32)
constexpr const char* kExe = ".exe";
#else
constexpr const char* kExe = "";
#endif

#if defined(_WIN32)
constexpr const char* kBuildOs = "windows";
#elif defined(__APPLE__)
constexpr const char* kBuildOs = "macos";
#else
constexpr const char* kBuildOs = "linux";
#endif

std::string projectName(const Project& project) { return project.name.empty() ? std::string("MealKitGame") : project.name; }

std::string releaseBin(const Project& project, const std::string& file) { return builtFile(buildRoot(project), "Release", "bin/" + file); }

std::string lossText(double percent) {
    char s[32];
    std::snprintf(s, sizeof(s), "%g", percent);
    return s;
}

bool startsWith(const std::string& s, const char* prefix) { return s.rfind(prefix, 0) == 0; }

} // namespace

std::string builtFile(const std::string& root, const std::string& config, const std::string& relative) {
    for (const fs::path& tree : {mkcontract::pathOf(root) / "build" / kBuildOs / config, mkcontract::pathOf(root) / "build" / config}) {
        const std::string path = mkcontract::utf8Of(tree / mkcontract::pathOf(relative));
        if (mkcontract::pathExists(path)) return path;
    }
    return {};
}

std::string buildRoot(const Project& project) {
    const fs::path dir = mkcontract::pathOf(project.directory);
    if (mkcontract::pathExists(mkcontract::utf8Of(dir / "build.bat"))) return project.directory;
    const fs::path samples = dir.parent_path();
    const fs::path engine = samples.parent_path();
    if (samples.filename() == "samples" && mkcontract::pathExists(mkcontract::utf8Of(engine / "build.bat")) &&
        (mkcontract::pathExists(mkcontract::utf8Of(engine / "engine" / "core")) || mkcontract::pathExists(mkcontract::utf8Of(engine / "engine" / "src" / "mealkit")))) // the layout of 0.9 and before
        return mkcontract::utf8Of(engine);
    return project.directory;
}

std::string headlessExe(const Project& project) { return releaseBin(project, projectName(project) + "_headless" + kExe); }
std::string memoryExe(const Project& project) { return builtFile(buildRoot(project), "Sanitize", "bin/" + projectName(project) + "_headless" + kExe); }

std::string memoryReport(const std::string& output) {
    for (const char* mark : {"ERROR: AddressSanitizer", "runtime error: "}) {
        const size_t at = output.find(mark);
        if (at == std::string::npos) continue;
        const size_t start = output.rfind('\n', at), end = output.find_first_of("\r\n", at);
        const size_t from = start == std::string::npos ? 0 : start + 1;
        return "memory check: " + output.substr(from, end == std::string::npos ? std::string::npos : end - from);
    }
    return {};
}

void memoryCheckEnvironment() {
#ifdef _WIN32
    if (!std::getenv("ASAN_OPTIONS")) _putenv_s("ASAN_OPTIONS", "detect_leaks=0");
#else
    setenv("ASAN_OPTIONS", "detect_leaks=0", 0);
#endif
}

std::string gameExe(const Project& project, const std::string& backend) {
    const std::string file = projectName(project) + kExe;
    return backend.empty() ? releaseBin(project, file) : builtFile(buildRoot(project), "Vulkan", "bin/" + file);
}

std::string newerSource(const Project& project, const std::string& exe) {
    std::error_code ec;
    const fs::path exePath = mkcontract::pathOf(exe);
    fs::file_time_type built = fs::last_write_time(exePath, ec);
    if (ec) return {};
    const fs::file_time_type log = fs::last_write_time(exePath.parent_path().parent_path() / ".ninja_log", ec);
    if (!ec) built = std::max(built, log);
    const auto newer = [&](const fs::path& p) {
        std::error_code failed;
        const fs::file_time_type t = fs::last_write_time(p, failed);
        return !failed && t > built;
    };
    // The first newer file under the folders (the editor looks at the same ones: Editor::startEngineCheck, GameModuleHost::olderThanSources)
    const auto look = [&](const fs::path& root, std::initializer_list<const char*> files, std::initializer_list<const char*> folders) -> std::string {
        for (const char* file : files)
            if (newer(root / file)) return mkcontract::utf8Of(root / file);
        for (const char* folder : folders) {
            std::error_code walk;
            constexpr auto options = fs::directory_options::skip_permission_denied | fs::directory_options::follow_directory_symlink;
            for (fs::recursive_directory_iterator it(root / folder, options, walk), end; !walk && it != end; it.increment(walk)) {
                const fs::path name = it->path().filename();
                std::error_code ignored;
                if (it->is_directory(ignored)) {
                    if (name == ".git" || name == "build" || name == "tests") it.disable_recursion_pending();
                    continue;
                }
                const fs::path ext = name.extension();
                const bool code = ext == ".h" || ext == ".hpp" || ext == ".cpp" || ext == ".inl" || ext == ".cmake" || name == "CMakeLists.txt" || name == "module.txt";
                if (code && newer(it->path())) return mkcontract::utf8Of(it->path());
            }
        }
        return {};
    };
    const std::string own = look(mkcontract::pathOf(project.directory), {"CMakeLists.txt"}, {"source", "sim", "view", "app", "modules"});
    if (!own.empty()) return own;
    // The engine is compiled into the game too. A sample has no engine line: its engine is the build root. An installed engine isn't edited
    fs::path engine = mkcontract::pathOf(project.engine);
    if (!fs::exists(engine / "engine", ec)) engine = mkcontract::pathOf(buildRoot(project));
    if (!fs::exists(engine / "engine", ec) || fs::exists(engine / "INSTALLED", ec)) return {};
    return look(engine, {"VERSION", "modules.lock", "CMakeLists.txt"}, {"engine", "modules", "cmake"});
}

std::vector<std::string> listScenarios(const Project& project) {
    std::vector<std::string> out;
    std::error_code ec;
    for (const fs::directory_entry& e : fs::directory_iterator(mkcontract::pathOf(project.directory) / "tests", ec))
        if (e.is_regular_file() && e.path().extension() == ".scenario") out.push_back(mkcontract::utf8Of(e.path()));
    std::sort(out.begin(), out.end());
    return out;
}

ScenarioResult parseScenarioOutput(const std::string& output, int exitCode) {
    ScenarioResult r;
    r.output = output;
    bool summary = false;
    for (const std::string& line : mkcontract::splitLines(output)) {
        if (startsWith(line, "SCENARIO ok ")) {
            summary = true;
            const size_t at = line.rfind(" checks=");
            if (at != std::string::npos) r.checks = static_cast<uint32_t>(std::strtoul(line.c_str() + at + 8, nullptr, 10));
        } else if (startsWith(line, "SCENARIO FAIL ")) {
            const size_t at = line.rfind(" failed=");
            if (at != std::string::npos && line.find('/', at) != std::string::npos) { // summary "failed=K/N"
                summary = true;
                r.failed = static_cast<uint32_t>(std::strtoul(line.c_str() + at + 8, nullptr, 10));
                r.checks = static_cast<uint32_t>(std::strtoul(line.c_str() + line.find('/', at) + 1, nullptr, 10));
            } else {
                r.failures.push_back(line.substr(14));
            }
        }
    }
    r.state = summary && exitCode == 0 && r.failed == 0 && r.failures.empty() ? ScenarioResult::State::Passed
                                                                               : ScenarioResult::State::Failed;
    if (!summary) r.failures.push_back("no SCENARIO line (exit code " + std::to_string(exitCode) + ")");
    else if (exitCode != 0 && r.failed == 0 && r.failures.empty()) r.failures.push_back("the checks passed, but the game ended with exit code " + std::to_string(exitCode));
    return r;
}

ScenarioResult scenarioResult(const std::string& output, int exitCode, double seconds, unsigned timedOut) {
    ScenarioResult r = parseScenarioOutput(output, exitCode);
    r.seconds = seconds;
    if (timedOut) r.state = ScenarioResult::State::Failed, r.failures.insert(r.failures.begin(), timeoutMessage(timedOut));
    return r;
}

std::vector<std::string> scenarioArgs(const std::string& headless, const std::string& scenario, bool updateExpected) {
    std::vector<std::string> args = {headless, "--test", scenario};
    if (updateExpected) args.push_back("--update-expected");
    return args;
}

std::string mpCaseName(const MpCase& c) {
    const MpCase usual;
    std::string what;
    const auto add = [&](const char* name, const std::string& value) { what += (what.empty() ? "" : ", ") + std::string(name) + " " + value; };
    if (c.clients != usual.clients) add("clients", std::to_string(c.clients));
    if (c.ticks != usual.ticks) add("ticks", std::to_string(c.ticks));
    if (c.lag) add("lag", std::to_string(c.lag));
    if (c.jitter) add("jitter", std::to_string(c.jitter));
    if (c.loss > 0.0) add("loss", lossText(c.loss));
    return what.empty() ? "mp_test" : "mp_test [" + what + "]";
}

unsigned mpTestTimeout(const MpCase& c) {
    // tools/mp_test.ps1 waits for each game in turn, ticks / 30 + 30 seconds at most, longer over a slow network
    const double each = (c.ticks / 30.0 + 30.0) * (1.0 + (c.lag + c.jitter) / 100.0);
    return static_cast<unsigned>((c.clients + 1) * each) + 120;
}

std::string timeoutMessage(unsigned seconds) { return "no end after " + std::to_string(seconds) + " s: stopped"; }

bool writeScenarioFromReport(const Report& report, const Project& project, std::string& scenarioPath, std::string& error) {
    if (!report.recording.valid) {
        error = "the report has no input recording";
        return false;
    }
    std::vector<uint8_t> bytes;
    if (report.entry.kind == Kind::Replay) {
        std::ifstream in(mkcontract::pathOf(report.entry.path), std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    } else {
        std::vector<ZipEntry> entries;
        bool repacked = false;
        if (!readReportFiles(report.entry.path, entries, repacked, error)) return false;
        for (ZipEntry& e : entries)
            if (e.name == "replay.rec") bytes = std::move(e.data);
    }
    if (bytes.empty()) {
        error = "cannot read the recording";
        return false;
    }
    const fs::path dir = mkcontract::pathOf(project.directory) / "tests";
    const std::string name = std::string(kindName(report.entry.kind)) + "_" + report.entry.name;
    scenarioPath = mkcontract::utf8Of(dir / (name + ".scenario"));
    const std::string recPath = mkcontract::utf8Of(dir / (name + ".rec"));
    if (mkcontract::pathExists(scenarioPath) || mkcontract::pathExists(recPath)) {
        error = "tests/" + name + ".scenario already exists";
        return false;
    }
    std::error_code ec;
    fs::create_directories(dir, ec);
    {
        std::ofstream out(mkcontract::pathOf(recPath), std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!out) {
            error = "cannot write " + recPath;
            return false;
        }
    }
    std::string text = "# From MkQA: " + std::string(kindName(report.entry.kind)) + " " + report.entry.name;
    if (!report.value("note").empty()) text += " \"" + report.value("note") + "\"";
    text += "\n# The checks below are every state value at the report's tick. Keep the ones that state the bug (fix it, then\n"
            "# make them say what should happen) and delete the rest.\n";
    text += "inputs " + name + ".rec\n";
    const std::string tick = report.value("tick");
    if (!tick.empty()) text += "ticks " + std::to_string(std::strtoul(tick.c_str(), nullptr, 10) + 1) + "\n"; // replays: all of it
    if (!report.value("scene").empty()) text += "scene " + report.value("scene") + "\n";
    if (!mkcontract::writeFile(scenarioPath, text)) {
        error = "cannot write " + scenarioPath;
        return false;
    }
    return true;
}

MpTestResult parseMpTestOutput(const std::string& output, int exitCode) {
    MpTestResult r;
    r.done = true;
    r.output = output;
    for (const std::string& line : mkcontract::splitLines(output))
        if (startsWith(line, "PASS:") || startsWith(line, "FAIL:")) r.line = line;
    r.passed = exitCode == 0 && startsWith(r.line, "PASS:");
    if (r.line.empty()) r.line = "FAIL: no result line (exit code " + std::to_string(exitCode) + ")";
    return r;
}

MpTestResult mpTestResult(const std::string& output, int exitCode, double seconds, unsigned timedOut) {
    MpTestResult r = parseMpTestOutput(output, exitCode);
    r.seconds = seconds;
    if (timedOut) r.passed = false, r.line = "FAIL: " + timeoutMessage(timedOut);
    return r;
}

namespace {

// XML text: the five entities, and control characters XML 1.0 doesn't allow left out
std::string xml(const std::string& s) {
    std::string out;
    for (const char c : s) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '"') out += "&quot;";
        else if (static_cast<unsigned char>(c) >= 32 || c == '\n' || c == '\t') out += c;
    }
    return out;
}

std::string secondsText(double seconds) {
    char s[32];
    std::snprintf(s, sizeof(s), "%.3f", seconds);
    return s;
}

} // namespace

TestCase testCase(const std::string& scenario, const ScenarioResult& r) {
    TestCase c;
    c.name = mkcontract::utf8Of(mkcontract::pathOf(scenario).stem());
    c.passed = r.state == ScenarioResult::State::Passed;
    c.skipped = r.state == ScenarioResult::State::NotRun || r.state == ScenarioResult::State::Running;
    c.seconds = r.seconds;
    for (const std::string& line : r.failures) c.message += (c.message.empty() ? "" : "\n") + line;
    c.output = r.output;
    return c;
}

TestCase testCase(const MpTestResult& r) { return {.name = "mp_test", .passed = r.passed, .seconds = r.seconds, .message = r.line, .output = r.output, .skipped = !r.done}; }

std::string junitXml(const std::string& suite, const std::vector<TestCase>& cases) {
    size_t failed = 0, skipped = 0;
    double seconds = 0.0;
    for (const TestCase& c : cases) failed += !c.passed && !c.skipped, skipped += c.skipped, seconds += c.seconds;
    std::string out = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<testsuites>\n  <testsuite name=\"" + xml(suite) + "\" tests=\"" + std::to_string(cases.size()) +
                      "\" failures=\"" + std::to_string(failed) + (skipped ? "\" skipped=\"" + std::to_string(skipped) : std::string()) + "\" time=\"" + secondsText(seconds) + "\">\n";
    for (const TestCase& c : cases) {
        out += "    <testcase classname=\"" + xml(suite) + "\" name=\"" + xml(c.name) + "\" time=\"" + secondsText(c.seconds) + "\"";
        if (c.passed && c.flaky) { // the element Maven's reports use for it, which Jenkins and others read
            out += ">\n      <flakyFailure message=\"" + xml(c.message.substr(0, c.message.find('\n'))) + "\">" + xml(c.message) + "</flakyFailure>\n    </testcase>\n";
            continue;
        }
        if (c.passed || c.skipped) {
            out += c.passed ? "/>\n" : "><skipped/></testcase>\n";
            continue;
        }
        out += ">\n      <failure message=\"" + xml(c.message.substr(0, c.message.find('\n'))) + "\">" + xml(c.message) + "</failure>\n";
        if (!c.output.empty()) out += "      <system-out>" + xml(c.output) + "</system-out>\n";
        out += "    </testcase>\n";
    }
    return out + "  </testsuite>\n</testsuites>\n";
}

std::vector<std::string> mpTestArgs(const Project& project, const MpCase& c) {
    // A reference sample has no engine line (its engine is the build root)
    std::string script = mkcontract::utf8Of(mkcontract::pathOf(project.engine) / "tools" / "mp_test.ps1");
    if (!mkcontract::pathExists(script)) script = mkcontract::utf8Of(mkcontract::pathOf(buildRoot(project)) / "tools" / "mp_test.ps1");
#if defined(_WIN32)
    std::vector<std::string> args = {"powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", script};
#else
    std::vector<std::string> args = {"pwsh", "-NoProfile", "-File", script};
#endif
    for (const std::string& a : {std::string("-Exe"), gameExe(project), std::string("-Headless"), std::string("-Clients"),
                                 std::to_string(c.clients), std::string("-Ticks"), std::to_string(c.ticks)})
        args.push_back(a);
    if (c.lag) args.push_back("-Lag"), args.push_back(std::to_string(c.lag));
    if (c.jitter) args.push_back("-Jitter"), args.push_back(std::to_string(c.jitter));
    if (c.loss > 0.0) args.push_back("-Loss"), args.push_back(lossText(c.loss));
    return args;
}

} // namespace mkqa
