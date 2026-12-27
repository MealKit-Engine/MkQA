// MkQA executable: SDL3 window + SDL_Renderer + Dear ImGui (same framework as MkAudio/Manager). The actual screen is App.
//   MkQA [--project <MealKit project folder>] [--select <report name>] [--file <.rec or report .zip>] [--lang ko|en] [--tests]
//        [--frames N --capture <png>]   --file: relative to the project's assets/ or folder, or a full path; it doesn't have to be one of the game's own
//   MkQA --list [--project <folder>] [--file <file>]   prints the game's reports and replays without a window (for tests/scripts); with --file only that file
//   MkQA --run-tests [--project <folder>] [--mp-test] [--junit <file.xml>] [--timeout <seconds>]   runs tests/*.scenario (and mp_test)
//        without a window, exit code 1 on a failure; --junit also writes the results for a CI service; a run over the time limit is
//        ended and fails (default 600 s for a scenario)
//   MkQA --make-scenario <report name or file> [--project <folder>]   tests/<kind>_<name>.scenario from a report's recording, checks filled
//   MkQA --version
#include "App.h"
#include "Strings.h"

#include <mkcontract/Files.h>
#include <mkcontract/User.h>

#include <mkkit/Jobs.h>
#include <mkkit/SdlApp.h>

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>
#include "kAppIconPng.h" // the app icon PNG (CMakeLists.txt mkkit_embed_file)

namespace {

bool openProject(const std::string& projectArg, mkqa::Project& project) {
    std::string directory = projectArg;
    if (directory.empty()) {
        const std::vector<std::string> recent = mkcontract::recentProjects();
        if (!recent.empty()) directory = recent[0];
    }
    if (mkqa::readProject(directory, project)) return true;
    std::printf("No project (use --project <folder>)\n");
    return false;
}

// The tests run what was built last
void warnOldBuild(const mkqa::Project& project, const std::string& exe) {
    const std::string changed = mkqa::newerSource(project, exe);
    if (!changed.empty()) std::printf("warning: the build is older than the code (%s changed): this runs the old game. Build it again\n", changed.c_str());
}

// One command line, waiting for it. timedOut: the limit when it ran past it, else 0
struct Run {
    std::string output;
    int exitCode = -1;
    double seconds = 0.0;
    unsigned timedOut = 0;
};
Run runNow(const std::vector<std::string>& args, unsigned timeoutSeconds) {
    mkkit::RunOptions options;
    options.stop = mkkit::StopMode::Kill;
    options.timeoutSeconds = timeoutSeconds;
    const auto begin = std::chrono::steady_clock::now();
    mkkit::RunResult r = mkkit::runProgram(args, options);
    return {std::move(r.output), r.exitCode, std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count(), r.timedOut ? timeoutSeconds : 0};
}

int runTests(const std::string& projectArg, bool mpTest, const std::string& junit, unsigned timeout) {
    mkqa::Project project;
    if (!openProject(projectArg, project)) return 1;
    const std::string headless = mkqa::headlessExe(project);
    if (headless.empty()) {
        std::printf("Build the game first: no %s_headless in %s/build/<os>/Release/bin\n", project.name.c_str(), mkqa::buildRoot(project).c_str());
        return 1;
    }
    warnOldBuild(project, headless);
    int failed = 0;
    std::vector<mkqa::TestCase> cases;
    for (const std::string& file : mkqa::listScenarios(project)) {
        const Run run = runNow(mkqa::scenarioArgs(headless, file, false), timeout ? timeout : mkqa::kScenarioTimeout);
        const mkqa::ScenarioResult r = mkqa::scenarioResult(run.output, run.exitCode, run.seconds, run.timedOut);
        const bool ok = r.state == mkqa::ScenarioResult::State::Passed;
        failed += !ok;
        std::printf("%s %s checks=%u\n", ok ? "ok  " : "FAIL", file.c_str(), r.checks);
        for (const std::string& line : r.failures) std::printf("     %s\n", line.c_str());
        cases.push_back(mkqa::testCase(file, r));
    }
    if (mpTest) {
        const Run run = runNow(mkqa::mpTestArgs(project, 3, 900), timeout ? timeout : mkqa::mpTestTimeout(3, 900));
        const mkqa::MpTestResult r = mkqa::mpTestResult(run.output, run.exitCode, run.seconds, run.timedOut);
        failed += !r.passed;
        std::printf("mp_test %s\n", r.line.c_str());
        cases.push_back(mkqa::testCase(r));
    }
    if (!junit.empty() && !mkcontract::writeFile(junit, mkqa::junitXml(project.name.empty() ? "MealKitGame" : project.name, cases))) {
        std::printf("Cannot write %s\n", junit.c_str());
        ++failed;
    }
    std::fflush(stdout);
    return failed ? 1 : 0;
}

int makeScenario(const std::string& projectArg, const std::string& name) {
    mkqa::Project project;
    if (!openProject(projectArg, project)) return 1;
    const std::string headless = mkqa::headlessExe(project);
    std::vector<mkqa::Entry> entries = mkqa::listEntries(mkqa::gameFolder(project.name));
    std::erase_if(entries, [&](const mkqa::Entry& e) { return e.name != name; });
    mkqa::Entry file;
    std::string fileError;
    if (entries.empty() && mkqa::fileEntry(mkqa::resolveFile(project, name), file, fileError)) entries.push_back(file);
    for (const mkqa::Entry& e : entries) {
        mkqa::Report report;
        mkqa::loadReport(e, report);
        std::string path, error;
        if (headless.empty()) error = "the game's headless executable isn't built";
        else if (mkqa::writeScenarioFromReport(report, project, path, error)) {
            warnOldBuild(project, headless);
            const Run run = runNow(mkqa::scenarioArgs(headless, path, true), mkqa::kScenarioTimeout);
            const mkqa::ScenarioResult r = mkqa::scenarioResult(run.output, run.exitCode, run.seconds, run.timedOut);
            std::printf("%s %s checks=%u\n", r.state == mkqa::ScenarioResult::State::Passed ? "saved" : "FAIL", path.c_str(), r.checks);
            return r.state == mkqa::ScenarioResult::State::Passed ? 0 : 1;
        }
        std::printf("Cannot save the scenario: %s\n", error.c_str());
        return 1;
    }
    std::printf("No report named %s\n", name.c_str());
    return 1;
}

// --list: the project's (else the most recent project's) game folder
int printList(const std::string& projectArg, const std::string& file) {
    std::string directory = projectArg;
    if (directory.empty()) {
        const std::vector<std::string> recent = mkcontract::recentProjects();
        if (!recent.empty()) directory = recent[0];
    }
    mkqa::Project project;
    if (!mkqa::readProject(directory, project)) {
        std::printf("No project (use --project <folder>)\n");
        return 1;
    }
    const std::string folder = mkqa::gameFolder(project.name);
    std::printf("game: %s %s\n", project.name.c_str(), folder.c_str());
    std::vector<mkqa::Report> reports;
    std::vector<mkqa::Entry> entries;
    if (file.empty()) {
        entries = mkqa::listEntries(folder);
    } else {
        std::string error;
        if (!mkqa::fileEntry(mkqa::resolveFile(project, file), entries.emplace_back(), error)) {
            std::printf("Cannot open %s: %s\n", file.c_str(), error.c_str());
            return 1;
        }
    }
    for (const mkqa::Entry& e : entries) mkqa::loadReport(e, reports.emplace_back());
    for (size_t i = 0; i < reports.size(); ++i) {
        const mkqa::Report& r = reports[i];
        const mkqa::Entry& e = r.entry;
        std::printf("%s %s", mkqa::kindName(e.kind), e.name.c_str());
        if (!r.error.empty()) std::printf(" error: %s", r.error.c_str());
        if (r.recording.valid) std::printf(" players %u ticks %u", r.recording.players, r.recording.ticks);
        if (!r.value("tick").empty()) std::printf(" tick %s", r.value("tick").c_str());
        if (!r.value("note").empty()) std::printf(" note \"%s\"", r.value("note").c_str());
        if (!r.crashSite.empty()) std::printf(" crash \"%s\" same %zu", r.crashSite.c_str(), mkqa::sameCrash(reports, i).size());
        std::printf("\n");
    }
    std::fflush(stdout);
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    std::string project;
    mkkit::CommonArgs common; // --frames, --capture, --lang, --select (mkkit/AppFrame.h)
    bool list = false, runTestsArg = false, mpTest = false, testsPage = false;
    std::string makeScenarioArg, junit, file;
    unsigned timeout = 0; // 0: the defaults
    for (int i = 1; i < argc; ++i) {
        if (common.take(i, argc, argv)) continue;
        if (std::strcmp(argv[i], "--project") == 0 && i + 1 < argc) project = argv[++i];
        else if (std::strcmp(argv[i], "--file") == 0 && i + 1 < argc) file = argv[++i];
        else if (std::strcmp(argv[i], "--list") == 0) list = true;
        else if (std::strcmp(argv[i], "--run-tests") == 0) runTestsArg = true;
        else if (std::strcmp(argv[i], "--junit") == 0 && i + 1 < argc) junit = argv[++i];
        else if (std::strcmp(argv[i], "--timeout") == 0 && i + 1 < argc) timeout = static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 10));
        else if (std::strcmp(argv[i], "--tests") == 0) testsPage = true;
        else if (std::strcmp(argv[i], "--mp-test") == 0) mpTest = true;
        else if (std::strcmp(argv[i], "--make-scenario") == 0 && i + 1 < argc) makeScenarioArg = argv[++i];
        else if (std::strcmp(argv[i], "--version") == 0) {
            std::printf("MkQA %s\n", MKQA_VERSION);
            return 0;
        }
    }
    if (project.empty() && !file.empty()) project = mkqa::projectAbove(file);
    if (list) return printList(project, file);
    if (runTestsArg) return runTests(project, mpTest, junit, timeout);
    if (!makeScenarioArg.empty()) return makeScenario(project, makeScenarioArg);

    mkqa::tool::App app;
    mkkit::SdlAppHooks hooks;
    hooks.start = [&](const mkkit::SdlAppHost& host) {
        app.window = host.window;
        app.iconFont = host.iconFont;
        app.renderer = host.renderer;
        app.languageOverride = common.lang;
        app.init(project, common.select, file, common.userDir("MealKit QA"));
        if (!common.commands.empty()) app.finishLoading(); // they act on the picked report
        app.shell().commandLine(common.commands, common.palette ? common.palette->c_str() : nullptr);
        if (testsPage) app.showTests();
        app.showCrash(host.crashReport);
    };
    hooks.frame = [&](double dt) { app.frame(dt); };
    hooks.done = [&] { return app.wantsQuit(); };
    hooks.title = [&] { return app.title(); };
    hooks.stop = [&] { app.shutdown(); };
    // The layout folder keeps the name from before the MkQA rename
    return mkkit::runSdlApp({.title = "MkQA", .width = 1300, .height = 820, .docking = true, .layoutName = "MealKit QA", .iconPng = kAppIconPng, .iconPngSize = sizeof(kAppIconPng), .version = MKQA_VERSION}, common, hooks);
}
