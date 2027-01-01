#include "mkqa/Runner.h"

#include "mkqa/Coverage.h"
#include "mkqa/History.h"

#include <mkcontract/Files.h>
#include <mkcontract/Text.h>
#include <mkkit/Jobs.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <string_view>
#include <system_error>
#include <utility>

namespace fs = std::filesystem;

namespace mkqa {
namespace {

constexpr uint32_t kMaxPlayers = 8; // engine session/Session.h
constexpr size_t kInputBytes = 8;

// A name no other run uses, also not one of another MkQA
std::string ownName() {
    static std::atomic<unsigned> count{0};
    static const unsigned mine = std::random_device{}();
    return std::to_string(mine) + "-" + std::to_string(++count);
}

std::string readText(const std::string& path) {
    std::string text;
    mkcontract::readFile(path, text);
    return text;
}

void removeFile(const std::string& path) {
    std::error_code ec;
    if (!path.empty()) fs::remove(mkcontract::pathOf(path), ec);
}

void replaceAll(std::string& s, const std::string& from, const std::string& to) {
    if (from.empty() || from == to) return;
    for (size_t at = 0; (at = s.find(from, at)) != std::string::npos; at += to.size()) s.replace(at, from.size(), to);
}

std::string buildLine(const std::string& output) {
    size_t at = output.find("Build: version ");
    if (at == std::string::npos) return {};
    at += 7;
    std::string line = output.substr(at, output.find('\n', at) - at);
    while (!line.empty() && line.back() == '\r') line.pop_back();
    return line;
}

// Why a program didn't do its work: the line of its output that says so
std::string programProblem(const std::string& output, int exitCode, const char* otherwise) {
    if (output.find("Unknown option: --fixed-fps") != std::string::npos) return "the game was built with an engine before 0.9.75, which can't draw the same frames twice: build it with a newer one";
    std::string found;
    for (const std::string& line : mkcontract::splitLines(output))
        for (const char* word : {"[FATAL]", "FATAL", "GOLDEN", "[ERROR]", "error:", "Error:", "Unknown option"})
            if (line.find(word) != std::string::npos && line.find(" -> ") == std::string::npos) {
                if (found.empty()) found = line;
                break;
            }
    if (!found.empty()) return found;
    return std::string(otherwise) + (exitCode ? " (exit code " + std::to_string(exitCode) + ")" : "");
}

// The case as the game's user folder: its saves in saves/, its other files (settings) beside that
bool copySaves(const std::string& from, const std::string& to) {
    std::error_code ec;
    const fs::path out = mkcontract::pathOf(to);
    fs::remove_all(out, ec);
    fs::create_directories(out / "saves", ec);
    if (ec) return false;
    for (const auto& entry : fs::directory_iterator(mkcontract::pathOf(from), ec)) {
        if (!entry.is_regular_file(ec)) continue;
        const fs::path name = entry.path().filename();
        if (!fs::copy_file(entry.path(), name.extension() == ".save" ? out / "saves" / name : out / name, ec)) return false;
    }
    return !ec;
}

// "" when the picture that was drawn is the approved one
std::string pictureProblem(const RunTask& task, const std::string& output, int exitCode) {
    std::string error;
    Picture shot, approved;
    if (exitCode != 0 || !mkcontract::pathExists(task.drawn)) return programProblem(output, exitCode, "no picture was drawn");
    if (task.drawn != task.picture) {
        std::error_code ec;
        fs::rename(mkcontract::pathOf(task.drawn), mkcontract::pathOf(task.picture), ec); // over the last one
        if (ec) return "cannot write " + task.picture;
    }
    removeFile(task.difference);
    if (!loadPicture(task.picture, shot, error)) return error;
    if (!mkcontract::pathExists(task.approved)) return "no approved picture yet: look at this one and approve it";
    if (!loadPicture(task.approved, approved, error)) return error;
    const PictureDiff diff = comparePictures(approved, shot, task.shot->tolerance, task.shot->ignored);
    if (!diff.marked.rgba.empty() && !savePicture(task.difference, diff.marked, error)) return error;
    return diff.problem;
}

template <typename T>
std::vector<T> orOne(const std::vector<T>& values, T usual) { return values.empty() ? std::vector<T>{usual} : values; }

} // namespace

const char* testStateName(TestState state) {
    switch (state) {
    case TestState::NotRun: return "not run";
    case TestState::Running: return "running";
    case TestState::Passed: return "passed";
    case TestState::Flaky: return "flaky";
    case TestState::Failed: return "failed";
    }
    return "?";
}

TestCase testCase(const TestResult& r) {
    TestCase c;
    c.name = r.id;
    c.passed = r.state == TestState::Passed || r.state == TestState::Flaky;
    c.flaky = r.state == TestState::Flaky;
    c.skipped = !r.ended();
    c.seconds = r.seconds;
    for (const std::string& line : r.failures) c.message += (c.message.empty() ? "" : "\n") + line;
    c.output = r.output;
    return c;
}

bool scenarioTask(const Project& project, const std::string& headless, const TestItem& item, const RunSettings& s, RunTask& out, std::string& error) {
    out = {};
    out.id = item.id;
    out.file = item.file;
    const std::string work = workFolder(project);
    const std::string file = scenarioToRun(item, mkcontract::joinPath(work, "variants"), error);
    if (file.empty()) return false;
    if (file != item.file) out.ran = file;
    out.args = scenarioArgs(headless, file, false);
    if (s.timeoutSeconds) out.timeoutSeconds = s.timeoutSeconds;
    out.repeat = std::max(1u, s.repeat);
    out.soakSeconds = s.soakSeconds;
    out.retries = s.retries;
    if (out.repeat > 1 || out.soakSeconds > 0.0 || out.retries > 0) out.hashFolder = mkcontract::joinPath(work, "hashes");
    return true;
}

bool perfTask(const Project& project, const TestItem& item, const std::vector<BuildRecord>& builds, const RunSettings& s, RunTask& out, std::string& error) {
    out = {};
    out.id = item.id, out.file = item.file;
    const std::vector<PerfTest> tests = readPerfTests(project);
    const auto it = std::find_if(tests.begin(), tests.end(), [&](const PerfTest& t) { return t.name == item.name; });
    const std::string game = gameExe(project), folder = mkcontract::joinPath(workFolder(project), "performance");
    if (it == tests.end()) error = "qa/performance.txt has no run " + item.name;
    else if (game.empty()) error = "the game isn't built (build/<os>/Release/bin)";
    else {
        std::error_code ec;
        fs::create_directories(mkcontract::pathOf(folder), ec);
        out.perf = std::make_shared<PerfTest>(*it);
        out.picture = mkcontract::joinPath(folder, item.name + ".txt"); // the game's report of the last run
        out.args = perfArgs(game, *it, out.picture);
        out.repeat = std::max(it->runs, s.repeat);
        out.timeoutSeconds = s.timeoutSeconds ? s.timeoutSeconds : static_cast<unsigned>(it->seconds + it->warmup) * 3 + 300;
        const BuildRecord now = buildOf({}, headlessExe(project));
        out.before = [builds, now = now.id, id = item.id, settings = it->settings()](const std::string& pc) { return perfBefore(builds, now, id, pc, settings); };
        return true;
    }
    return false;
}

bool pictureTask(const Project& project, const TestItem& item, const RunSettings& s, RunTask& out, std::string& error) {
    out = {};
    out.id = item.id, out.file = item.file;
    const std::vector<Shot> shots = readShots(project);
    const auto it = std::find_if(shots.begin(), shots.end(), [&](const Shot& t) { return t.name == item.name; });
    if (it == shots.end()) return error = "tests/golden/shots.txt has no shot " + item.name, false;
    out.shot = std::make_shared<Shot>(*it);
    out.picture = shotPicture(project, item.id);
    out.approved = approvedPicture(project, item.name);
    out.difference = diffPicture(project, item.id);
    out.retries = s.retries;
    out.repeat = std::max(1u, s.repeat);
    out.soakSeconds = s.soakSeconds;
    out.timeoutSeconds = s.timeoutSeconds ? s.timeoutSeconds : kPictureTimeout;
    const fs::path folder = mkcontract::pathOf(out.picture).parent_path();
    if (!it->game) {
        const std::string renderer = sceneRenderer(project, item.backend);
        if (renderer.empty()) return out.needs = "MkRender", error = "a scene shot is drawn by MkRender, which isn't installed (get it in MkManager, or name its folder in MEALKIT_TOOLS)", false;
        // One shot per program: MkRender saves <name>.png into a folder, so each gets its own
        const std::string own = mkcontract::utf8Of(folder / mkcontract::pathOf("scene-" + mkcontract::utf8Of(mkcontract::pathOf(out.picture).stem())));
        const std::string list = mkcontract::joinPath(own, "shots.txt");
        if (!mkcontract::writeFile(list, it->line + "\n")) return error = "cannot write " + list, false;
        out.drawn = mkcontract::joinPath(own, it->name + ".png");
        out.args = {renderer, "--project", project.directory, "--render-golden", list, own};
        return true;
    }
    const std::string game = gameExe(project, item.backend);
    if (game.empty()) return error = "the game isn't built (build/<os>/Release/bin)", false;
    if (const std::string engine = engineVersion(project); !engine.empty() && compareVersions(engine, "0.9.75") < 0)
        return error = "pictures of the game need engine 0.9.75 or newer (this project has " + engine + ")", false;
    std::error_code ec;
    fs::create_directories(folder, ec);
    out.drawn = out.picture;
    out.args = {game, "--fixed-fps", "60", "--hidden", "--mute", "--no-mods", "--size", std::to_string(it->width), std::to_string(it->height), "--seed", std::to_string(it->seed), "--capture", out.picture};
    if (it->frame) {
        out.args.insert(out.args.end(), {"--frames", std::to_string(it->frame)});
        if (!it->press.empty()) out.args.insert(out.args.end(), {"--ui-press", it->press});
    } else {
        const uint32_t tick = std::max(1u, tickOf(it->when, project.tickRate));
        out.args.insert(out.args.end(), {std::to_string(tick), "--exit-tick", std::to_string(tick + 2)}); // the picture is drawn a frame later
        if (it->inputs.empty()) out.args.push_back("--bot");
        else {
            const std::string recording = mkcontract::utf8Of((mkcontract::pathOf(project.directory) / "tests" / mkcontract::pathOf(it->inputs)).lexically_normal());
            Entry entry;
            Report report;
            if (!fileEntry(recording, entry, error) || !loadReport(entry, report)) return error = "cannot read the recording " + recording, false;
            if (report.recording.ticks < tick + 3) return error = "the recording has only " + std::to_string(report.recording.ticks) + " ticks", false;
            out.args.insert(out.args.end(), {"--replay", recording});
        }
    }
    if (!it->scene.empty()) out.args.insert(out.args.end(), {"--scene", it->scene});
    return true;
}

bool saveTask(const Project& project, const TestItem& item, const RunSettings& s, RunTask& out, std::string& error) {
    out = {};
    out.id = item.id, out.file = item.file;
    out.saveCase = mkcontract::utf8Of(mkcontract::pathOf(item.file).parent_path());
    for (const std::string& f : saveFiles(out.saveCase)) out.saves.push_back(mkcontract::utf8Of(mkcontract::pathOf(f).filename()));
    if (out.saves.empty()) return error = "no .save files in " + out.saveCase, false;
    const std::string game = gameExe(project);
    if (game.empty()) return error = "the game isn't built (build/<os>/Release/bin)", false;
    out.saveCopy = mkcontract::joinPath(mkcontract::joinPath(workFolder(project), "saves"), item.name + "-" + ownName());
    out.args = {game, "--fixed-fps", "60", "--hidden", "--mute", "--no-mods", "--frames", "120", "--user-folder", out.saveCopy};
    out.retries = s.retries;
    out.repeat = std::max(1u, s.repeat);
    out.soakSeconds = s.soakSeconds;
    out.timeoutSeconds = s.timeoutSeconds ? s.timeoutSeconds : kPictureTimeout;
    return true;
}

std::string saveProblem(const std::vector<std::string>& files, const std::string& output, int exitCode) {
    if (output.find("Unknown option: --user-folder") != std::string::npos) return "the game was built with an engine that can't check saves yet: build it with a newer one";
    std::string problems;
    const std::vector<std::string> lines = mkcontract::splitLines(output);
    for (const std::string& line : lines)
        if (const size_t at = line.find("Save problem: "); at != std::string::npos) problems += (problems.empty() ? "" : "\n") + line.substr(at);
    if (exitCode != 0) return programProblem(output, exitCode, "the game didn't run");
    if (!problems.empty()) return problems;
    for (const std::string& file : files) {
        const bool loaded = std::any_of(lines.begin(), lines.end(), [&](const std::string& line) {
            return line.find("Save loaded: ") != std::string::npos && line.find("/saves/" + file + " ") != std::string::npos;
        });
        if (!loaded) return "the game never loaded " + file;
    }
    return {};
}

bool screenTask(const Project& project, const TestItem& item, const RunSettings& s, RunTask& out, std::string& error) {
    out = {};
    out.id = item.id, out.file = item.file;
    const std::string editor = suiteTool(project, "MkUI");
    if (editor.empty()) return out.needs = "MkUI", error = "screens are checked by MkUI, which isn't installed (get it in MkManager, or name its folder in MEALKIT_TOOLS)", false;
    out.screens = true;
    out.args = {editor, "--layout-check", "--project", project.directory};
    if (!item.name.empty()) out.args.insert(out.args.end(), {"--game-lang", item.name});
    out.retries = s.retries;
    out.timeoutSeconds = s.timeoutSeconds ? s.timeoutSeconds : kScenarioTimeout;
    return true;
}

bool parseScreenCheck(const std::string& output, uint32_t& screens, uint32_t& failed, std::vector<std::string>& problems) {
    screens = failed = 0;
    problems.clear();
    std::string file; // of the failing screen whose lines follow
    bool done = false;
    // Not splitLines: it trims, and the indent says which lines belong to a screen
    for (size_t at = 0; at < output.size();) {
        size_t end = output.find('\n', at);
        if (end == std::string::npos) end = output.size();
        std::string line = output.substr(at, end - at);
        at = end + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("  ", 0) == 0) {
            if (!file.empty() && line.rfind("  note: ", 0) != 0) problems.push_back(file + ": " + line.substr(2));
            continue;
        }
        file.clear();
        if (line.rfind("LAYOUT ok ", 0) == 0) ++screens;
        else if (line.rfind("LAYOUT FAIL ", 0) == 0) {
            ++screens, ++failed;
            file = line.substr(12, line.rfind(':') == std::string::npos ? std::string::npos : line.rfind(':') - 12);
        }
        if (line.rfind("LAYOUT PASS: ", 0) == 0 || line.rfind("LAYOUT FAIL: ", 0) == 0) done = true;
    }
    return done;
}

bool itemTask(const Project& project, const TestItem& item, const std::vector<BuildRecord>& builds, const RunSettings& s, RunTask& out, std::string& error) {
    if (s.memoryCheck || s.coverage) {
        out = {};
        out.id = item.id, out.file = item.file;
        if (item.kind != TestKind::Scenario) return error = "performance, picture, save and screen tests don't run with memory checks or coverage", false;
        const std::string headless = s.coverage ? coverageExe(project) : memoryExe(project);
        if (headless.empty()) return error = s.coverage ? "the game isn't built for coverage (build.ps1 -Config Coverage)" : "the game isn't built with memory checks (build.ps1 -Config Sanitize)", false;
        if (!scenarioTask(project, headless, item, s, out, error)) return false;
        if (!s.timeoutSeconds) out.timeoutSeconds = kScenarioTimeout * 4; // checked code is several times slower
        return true;
    }
    if (item.kind == TestKind::Performance) return perfTask(project, item, builds, s, out, error);
    if (item.kind == TestKind::Picture) return pictureTask(project, item, s, out, error);
    if (item.kind == TestKind::Save) return saveTask(project, item, s, out, error);
    if (item.kind == TestKind::Screens) return screenTask(project, item, s, out, error);
    const std::string headless = headlessExe(project);
    if (!headless.empty()) return scenarioTask(project, headless, item, s, out, error);
    out = {};
    out.id = item.id, out.file = item.file;
    error = "the game isn't built (build/<os>/Release/bin)";
    return false;
}

RunTask mpTask(const Project& project, const MpCase& c, const RunSettings& s) {
    RunTask t;
    t.id = mpCaseName(c);
    t.args = mpTestArgs(project, c);
    t.timeoutSeconds = s.timeoutSeconds ? s.timeoutSeconds : mpTestTimeout(c);
    t.multiplayer = true;
    t.repeat = std::max(1u, s.repeat);
    t.soakSeconds = s.soakSeconds;
    t.retries = s.retries;
    return t;
}

std::vector<double> numberList(const std::string& text) {
    std::vector<double> out;
    for (const char* at = text.c_str(); *at;) {
        char* end = nullptr;
        const double v = std::strtod(at, &end);
        if (end == at) ++at;
        else out.push_back(v), at = end;
    }
    return out;
}

std::vector<MpCase> mpMatrix(uint32_t ticks, const std::vector<uint32_t>& clients, const std::vector<uint32_t>& lag, const std::vector<uint32_t>& jitter, const std::vector<double>& loss) {
    const MpCase usual;
    std::vector<MpCase> out;
    for (const uint32_t c : orOne(clients, usual.clients))
        for (const uint32_t l : orOne(lag, 0u))
            for (const uint32_t j : orOne(jitter, 0u))
                for (const double p : orOne(loss, 0.0))
                    if (out.size() < kMaxMatrix) out.push_back({std::clamp(c, 1u, kMaxPlayers - 1), ticks ? ticks : usual.ticks, l, j, std::clamp(p, 0.0, 100.0)});
    return out;
}

std::string randomName(const RandomInput& input) {
    return "random [seed " + std::to_string(input.seed) + (input.players > 1 ? ", players " + std::to_string(input.players) : "") + (input.scene.empty() ? "" : ", scene " + input.scene) + "]";
}

std::vector<uint8_t> randomRecording(const RandomInput& input) {
    const uint32_t players = std::clamp(input.players, 1u, kMaxPlayers);
    std::vector<uint8_t> out = {'M', 'K', 'I', 'N', 'P', 'U', 'T', '1'};
    const auto put = [&](uint64_t v, int bytes) {
        for (int i = 0; i < bytes; ++i) out.push_back(static_cast<uint8_t>(v >> (8 * i)));
    };
    put(3, 4), put(players, 4), put(input.seed, 8), put(0, 4), put(0, 4), put(0, 8); // engine game/InputRecord.cpp
    for (uint32_t p = 0; p < players; ++p) put(0, 1);                               // no loadout
    // Own numbers: std's distributions differ between libraries, and the same seed should find the same bug on every PC
    uint64_t state = input.seed ^ 0x6d6b7161u;
    const auto next = [&] { // splitmix64
        uint64_t z = (state += 0x9e3779b97f4a7c15u);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9u;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebu;
        return z ^ (z >> 31);
    };
    std::vector<uint64_t> held(players, 0);
    for (uint32_t t = 0; t < input.ticks; ++t) {
        for (uint64_t& h : held) {
            // Held for a third of a second on average; some bytes stay 0, so also what needs few buttons happens
            if (next() % 10 == 0) h = next() & (next() | next());
            if (next() % 60 == 0) h = 0;
            put(h, static_cast<int>(kInputBytes));
        }
        put(0, 2), put(0, 8); // no commands, no hash
    }
    return out;
}

bool randomTask(const Project& project, const std::string& headless, const RandomInput& input, const RunSettings& s, RunTask& out, std::string& error) {
    out = {};
    std::string name = "random_seed" + std::to_string(input.seed) + "_" + std::to_string(input.players) + "p";
    out.id = randomName(input);
    if (!input.scene.empty()) name += "_" + mkcontract::utf8Of(mkcontract::pathOf(input.scene).stem());
    const std::string folder = mkcontract::joinPath(workFolder(project), "random");
    out.file = mkcontract::joinPath(folder, name + ".scenario");
    const std::vector<uint8_t> bytes = randomRecording(input);
    // The state at the end becomes the checks of the second run: with the hashes that shows whether it comes out the same twice
    std::string text = "# From MkQA: random input\ninputs " + name + ".rec\n";
    if (!input.scene.empty()) text += "scene " + input.scene + "\n";
    if (!mkcontract::writeFile(out.file, text) || !mkcontract::writeFile(mkcontract::joinPath(folder, name + ".rec"), std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()))) {
        error = "cannot write to " + folder;
        return false;
    }
    out.args = scenarioArgs(headless, out.file, false);
    if (s.timeoutSeconds) out.timeoutSeconds = s.timeoutSeconds;
    out.repeat = std::max(2u, s.repeat);
    out.hashFolder = mkcontract::joinPath(workFolder(project), "hashes");
    out.random = true;
    return true;
}

long long firstDifference(const std::string& a, const std::string& b) {
    size_t i = 0, k = 0;
    while (i < a.size() && k < b.size()) {
        const size_t endA = std::min(a.find('\n', i), a.size()), endB = std::min(b.find('\n', k), b.size());
        if (endA == a.size() || endB == b.size()) break; // a line that was still being written
        if (a.compare(i, endA - i, b, k, endB - k) != 0) return std::strtoll(a.c_str() + i, nullptr, 10);
        i = endA + 1, k = endB + 1;
    }
    return -1;
}

TestResult runTask(const RunTask& task, const std::function<bool()>& stopRequested, const std::function<void(const TestResult&)>& progress) {
    using Clock = std::chrono::steady_clock;
    const auto secondsSince = [](Clock::time_point t) { return std::chrono::duration<double>(Clock::now() - t).count(); };
    TestResult r;
    r.id = task.id;
    r.file = task.file;
    r.state = TestState::Running;
    const bool looking = task.repeat > 1 || task.soakSeconds > 0.0; // looks for a run that fails, else the first that passes is enough
    const Clock::time_point begin = Clock::now();
    std::vector<PerfValues> perf;
    std::string firstHashes, lastHashes;
    double total = 0.0;
    unsigned tries = looking ? task.repeat : 1 + task.retries;
    bool stopped = false;
    for (unsigned run = 0; run < tries || (task.soakSeconds > 0.0 && secondsSince(begin) < task.soakSeconds); ++run) {
        std::vector<std::string> args = task.args;
        if (task.random && run == 0) args.push_back("--update-expected");
        std::string hashFile;
        if (!task.saves.empty() && !copySaves(task.saveCase, task.saveCopy)) {
            r.failures = {"cannot copy the saves to " + task.saveCopy};
            r.failedRuns = ++r.runs;
            break;
        }
        if (task.perf || task.shot) removeFile(task.shot ? task.drawn : task.picture); // an old one would pass for this run's
        if (task.perf) removeFile(task.picture + ".frames"), removeFile(task.picture + ".zones");
        if (!task.hashFolder.empty()) {
            std::error_code ec;
            fs::create_directories(mkcontract::pathOf(task.hashFolder), ec);
            hashFile = mkcontract::joinPath(task.hashFolder, ownName() + ".txt");
            args.push_back("--hash-log"), args.push_back(hashFile);
        }
        mkkit::RunOptions options;
        options.stop = mkkit::StopMode::Kill; // with the games mp_test started
        options.timeoutSeconds = task.timeoutSeconds;
        options.stopRequested = stopRequested;
        const Clock::time_point runBegin = Clock::now();
        mkkit::RunResult done = mkkit::runProgram(args, options);
        const double seconds = secondsSince(runBegin);
        const std::string hashes = hashFile.empty() ? std::string() : readText(hashFile);
        removeFile(hashFile);
        if (done.stopped && !done.timedOut) {
            stopped = true;
            break;
        }
        const unsigned limit = done.timedOut ? task.timeoutSeconds : 0;
        bool passed;
        uint32_t checks = 0, failed = 0;
        std::vector<std::string> failures;
        if (task.perf) {
            PerfRun one;
            passed = !limit && done.exitCode == 0 && parsePerfRun(done.output, readText(task.picture), one);
            if (const std::vector<float> frames = passed ? parseFrames(readText(task.picture + ".frames")) : std::vector<float>(); !frames.empty()) {
                one.values.emplace_back("hitches", static_cast<double>(hitches(frames).size()));
                addHitchSystems(r.perf.blamed, hitchSystems(frames, blameHitches(frames, parseZones(readText(task.picture + ".zones")))));
            }
            if (passed) perf.push_back(one.values), r.perf.pc = one.pc;
            else failures.push_back(limit ? timeoutMessage(limit) : programProblem(done.output, done.exitCode, "the game ended without a benchmark"));
        } else if (task.shot) {
            const std::string problem = limit ? timeoutMessage(limit) : pictureProblem(task, done.output, done.exitCode);
            passed = problem.empty();
            checks = 1, failed = !passed;
            if (!passed) failures.push_back(problem);
        } else if (!task.saves.empty()) {
            const std::string problem = limit ? timeoutMessage(limit) : saveProblem(task.saves, done.output, done.exitCode);
            passed = problem.empty();
            checks = static_cast<uint32_t>(task.saves.size()), failed = !passed;
            if (!passed) failures.push_back(problem);
            std::error_code ec;
            fs::remove_all(mkcontract::pathOf(task.saveCopy), ec);
        } else if (task.screens) {
            const bool finished = parseScreenCheck(done.output, checks, failed, failures);
            if (limit) failures = {timeoutMessage(limit)};
            else if (!finished) failures = {programProblem(done.output, done.exitCode, "MkUI didn't finish the check")};
            passed = !limit && finished && done.exitCode == 0 && failures.empty();
            if (!passed && failures.empty()) failures = {programProblem(done.output, done.exitCode, "the screen check failed")};
        } else if (task.multiplayer) {
            const MpTestResult m = mpTestResult(done.output, done.exitCode, seconds, limit);
            passed = m.passed;
            if (!passed) failures.push_back(m.line);
        } else {
            replaceAll(done.output, task.ran, task.file);
            ScenarioResult s = scenarioResult(done.output, done.exitCode, seconds, limit);
            passed = s.state == ScenarioResult::State::Passed;
            checks = s.checks, failed = s.failed, failures = std::move(s.failures);
            if (const std::string report = passed ? std::string() : memoryReport(done.output); !report.empty()) failures.insert(failures.begin(), report);
        }
        if (run == 0) firstHashes = hashes;
        else if (const long long tick = firstDifference(firstHashes, hashes); tick >= 0) {
            passed = false;
            failures.push_back("not the same twice: run " + std::to_string(run + 1) + " differs from run 1 from tick " + std::to_string(tick) + " on, with the same input");
            tries = std::min(tries, run + 1); // no more tries: a pass now would say nothing
        }
        ++r.runs;
        total += seconds;
        r.seconds = total / r.runs;
        if (r.build.empty()) r.build = buildLine(done.output);
        const bool firstFailure = !passed && r.failedRuns == 0;
        r.failedRuns += !passed;
        if (r.failedRuns == 0 || firstFailure) r.output = std::move(done.output), r.checks = checks, r.failed = failed, r.failures = std::move(failures);
        else if (!passed && !failures.empty() && failures.back().rfind("not the same twice", 0) == 0) r.failures.push_back(failures.back());
        if (!looking && passed) break;
        if ((task.random || task.perf) && !passed) break; // the seed is what counts; a benchmark that doesn't run won't the next time
        if (progress && (run + 1 < tries || task.soakSeconds > 0.0)) progress(r);
        if (stopRequested && stopRequested()) {
            stopped = true;
            break;
        }
    }
    if (task.perf && !stopped && r.failedRuns == 0) { // the runs together are the result
        r.perf.values = middleValues(perf);
        r.perfSettings = task.perf->settings();
        r.failures = perfProblems(*task.perf, r.perf.values, task.before ? task.before(r.perf.pc) : std::vector<PerfValues>());
        if (!r.perf.blamed.empty()) // a budget for hitches that was missed says where to look
            for (std::string& f : r.failures)
                if (f.rfind("Hitches ", 0) == 0) f += "; " + hitchText(r.perf.blamed.front());
        r.checks = static_cast<uint32_t>(r.perf.values.size()), r.failed = static_cast<uint32_t>(r.failures.size());
        r.state = r.failures.empty() ? TestState::Passed : TestState::Failed;
        return r;
    }
    const bool different = std::any_of(r.failures.begin(), r.failures.end(), [](const std::string& f) { return f.rfind("not the same twice", 0) == 0; });
    if (stopped && r.runs == 0) r.state = TestState::NotRun;
    else if (r.failedRuns == 0) r.state = stopped && !looking ? TestState::NotRun : TestState::Passed;
    else if (looking || different || r.failedRuns == r.runs) r.state = TestState::Failed;
    else r.state = TestState::Flaky;
    if (task.random && r.state != TestState::Failed) {
        removeFile(task.file);
        removeFile(task.file.substr(0, task.file.size() - 9) + ".rec");
    }
    return r;
}

StateFields readStateFields(const Project& project, const std::string& headless, const ScenarioDoc& doc, const std::string& folder, uint32_t tick) {
    StateFields out;
    mkkit::RunOptions options;
    options.stop = mkkit::StopMode::Kill;
    options.timeoutSeconds = 60;
    const auto run = [&](const std::vector<std::string>& args) {
        mkkit::RunResult r = mkkit::runProgram(args, options);
        if (out.build.empty()) out.build = buildLine(r.output);
        return r;
    };
    const auto failed = [&](const std::string& output, bool timedOut = false) {
        out.list.clear();
        if (timedOut) return out.error = timeoutMessage(options.timeoutSeconds), out;
        out.error = output.substr(output.size() > 300 ? output.size() - 300 : 0);
        return out;
    };
    const std::string inputs = doc.value("inputs");
    const mkkit::RunResult bot = run(fieldArgs(headless, doc, inputs.empty() ? std::max(1u, tick) : 1)); // the game takes 0 for no end
    out.list = parseFields(bot.output);
    if (out.list.empty() || inputs.empty()) return out.list.empty() ? failed(bot.output, bot.timedOut) : out;

    // The bot's run has the names, but other players and slots than the recording: --state-trace has those, without some kinds of values. So both
    // give names, and a scenario whose checks all fail says what each one is
    const std::string recording = mkcontract::utf8Of(mkcontract::pathOf(folder) / mkcontract::pathOf(inputs));
    const std::string work = mkcontract::joinPath(workFolder(project), "fields"), name = ownName();
    const std::string trace = mkcontract::joinPath(work, name + ".txt"), probe = mkcontract::joinPath(work, name + ".scenario");
    std::error_code ec;
    fs::create_directories(mkcontract::pathOf(work), ec);
    std::vector<std::string> args = {headless, "--replay-inputs", recording, "--exit-tick", std::to_string(std::max(1u, tick)), "--state-trace", trace, "--state-trace-every", "4000000000"};
    if (const std::string scene = doc.value("scene"); !scene.empty()) args.push_back("--scene"), args.push_back(scene);
    const mkkit::RunResult replay = run(args);
    const std::string traced = readText(trace);
    removeFile(trace);
    std::vector<std::string> names;
    uint32_t end = 0;
    for (const std::string& line : mkcontract::splitLines(traced)) {
        const size_t space = line.find(' ');
        if (space == std::string::npos) continue;
        if (line.rfind("T ", 0) == 0) end = static_cast<uint32_t>(std::strtoul(line.c_str() + 2, nullptr, 10)), names.clear();
        else names.push_back(line.substr(0, space));
    }
    if (names.empty() || replay.timedOut) return failed(replay.output, replay.timedOut);
    if (tick > end) return failed("the recording ends at tick " + std::to_string(end));
    for (const auto& [path, value] : out.list) names.push_back(path);
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());

    const std::string way = pathFrom(work, recording);
    if (way.empty()) return failed("the recording is on another drive than " + work);
    std::string text = "inputs " + way + "\nticks " + std::to_string(tick + 1) + "\n";
    if (const std::string scene = doc.value("scene"); !scene.empty()) text += "scene " + scene + "\n";
    for (const std::string& path : names)
        if (path.find(' ') == std::string::npos) text += "tick " + std::to_string(tick) + " " + path + " == ?\n";
    if (!mkcontract::writeFile(probe, text)) return failed("cannot write " + probe);
    const mkkit::RunResult asked = run(scenarioArgs(headless, probe, false));
    removeFile(probe);
    out.list.clear();
    const std::string prefix = " tick " + std::to_string(tick) + " ", middle = " == ? (got ";
    for (const std::string& line : parseScenarioOutput(asked.output, asked.exitCode).failures) {
        const size_t from = line.find(prefix), to = line.find(middle);
        if (from == std::string::npos || to == std::string::npos || line.back() != ')') continue;
        std::string value = line.substr(to + middle.size(), line.size() - 1 - to - middle.size());
        if (constexpr std::string_view note = " (cannot read the expected value)"; value.ends_with(note)) value.resize(value.size() - note.size()); // "?" isn't one
        if (value.rfind("(no such", 0) != 0 && value.rfind("(not a single", 0) != 0) out.list.emplace_back(line.substr(from + prefix.size(), to - from - prefix.size()), value);
    }
    return out.list.empty() ? failed(asked.output) : out;
}

std::string askBuild(const std::string& headless) {
    if (headless.empty()) return {};
    mkkit::RunOptions options;
    options.stop = mkkit::StopMode::Kill;
    options.timeoutSeconds = 60;
    return buildLine(mkkit::runProgram({headless, "--exit-tick", "1"}, options).output);
}

unsigned usualJobs() { return std::clamp(std::thread::hardware_concurrency() / 2, 1u, 8u); }

Runner::~Runner() {
    stop();
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_quit = true;
    }
    m_wake.notify_all();
    for (std::thread& t : m_threads) t.join();
}

void Runner::add(std::vector<RunTask> tasks, unsigned jobs) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_jobs = jobs ? jobs : usualJobs();
    for (RunTask& t : tasks) {
        TestResult r;
        r.id = t.id, r.file = t.file, r.state = TestState::Running;
        m_news.push_back(std::move(r));
        m_waiting.push_back(std::move(t));
    }
    while (m_threads.size() < std::min(m_jobs, m_waiting.size() + m_running)) m_threads.emplace_back([this] { loop(); });
    m_wake.notify_all();
}

void Runner::stop() {
    std::lock_guard<std::mutex> lock(m_mutex);
    ++m_stops;
    for (const RunTask& t : m_waiting) {
        TestResult r;
        r.id = t.id, r.file = t.file;
        m_news.push_back(std::move(r));
    }
    m_waiting.clear();
    if (m_running == 0) m_idle.notify_all();
}

std::vector<TestResult> Runner::take() {
    std::lock_guard<std::mutex> lock(m_mutex);
    return std::exchange(m_news, {});
}

size_t Runner::left() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_waiting.size() + m_running;
}

void Runner::wait() {
    std::unique_lock<std::mutex> lock(m_mutex);
    m_idle.wait(lock, [this] { return m_waiting.empty() && m_running == 0; });
}

void Runner::loop() {
    std::unique_lock<std::mutex> lock(m_mutex);
    for (;;) {
        // The next one that may start now: mp_test and the benchmarks only when nothing else runs, so scenarios behind it go first
        const auto pick = [this] {
            if (m_alone || m_running >= m_jobs) return m_waiting.end();
            return std::find_if(m_waiting.begin(), m_waiting.end(), [this](const RunTask& t) { return !t.alone() || m_running == 0; });
        };
        m_wake.wait(lock, [&] { return m_quit || pick() != m_waiting.end(); });
        if (m_quit) return;
        const auto it = pick();
        const RunTask task = std::move(*it);
        m_waiting.erase(it);
        ++m_running;
        m_alone = task.alone();
        const unsigned stops = m_stops;
        lock.unlock();
        TestResult r = runTask(task, [this, stops] { return m_stops != stops; }, [this](const TestResult& between) {
            std::lock_guard<std::mutex> inner(m_mutex);
            m_news.push_back(between);
        });
        lock.lock();
        --m_running;
        if (task.alone()) m_alone = false;
        m_news.push_back(std::move(r));
        m_wake.notify_all();
        if (m_waiting.empty() && m_running == 0) m_idle.notify_all();
    }
}

} // namespace mkqa
