// MkQA executable: SDL3 window + SDL_Renderer + Dear ImGui (same framework as MkAudio/Manager). The actual screen is App.
//   MkQA [--project <MealKit project folder>] [--select <report name>] [--lang ko|en] [--tests] [--frames N --capture <png>]
//   MkQA --list [--project <folder>]   prints the game's reports and replays without a window (for tests/scripts)
//   MkQA --run-tests [--project <folder>] [--mp-test]   runs tests/*.scenario (and mp_test) without a window, exit code 1 on a failure
//   MkQA --make-scenario <report name> [--project <folder>]   tests/<kind>_<name>.scenario from a report's recording, checks filled
//   MkQA --version
#include "App.h"
#include "Strings.h"

#include <mkcontract/User.h>


#include <mkkit/SdlApp.h>

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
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

// One command line, waiting for it
mkqa::tool::Runner::Job runNow(std::vector<std::string> args) {
    mkqa::tool::Runner runner;
    runner.add(std::move(args));
    for (;;) {
        std::vector<mkqa::tool::Runner::Job> done = runner.takeFinished();
        if (!done.empty()) return done[0];
        SDL_Delay(20);
    }
}

int runTests(const std::string& projectArg, bool mpTest) {
    mkqa::Project project;
    if (!openProject(projectArg, project)) return 1;
    const std::string headless = mkqa::headlessExe(project);
    if (headless.empty()) {
        std::printf("Build the game first: no %s_headless in %s/build/<os>/Release/bin\n", project.name.c_str(), mkqa::buildRoot(project).c_str());
        return 1;
    }
    int failed = 0;
    for (const std::string& file : mkqa::listScenarios(project)) {
        const mkqa::tool::Runner::Job job = runNow(mkqa::scenarioArgs(headless, file, false));
        const mkqa::ScenarioResult r = mkqa::parseScenarioOutput(job.output, job.exitCode);
        const bool ok = r.state == mkqa::ScenarioResult::State::Passed;
        failed += !ok;
        std::printf("%s %s checks=%u\n", ok ? "ok  " : "FAIL", file.c_str(), r.checks);
        for (const std::string& line : r.failures) std::printf("     %s\n", line.c_str());
    }
    if (mpTest) {
        const mkqa::tool::Runner::Job job = runNow(mkqa::mpTestArgs(project, 3, 900));
        const mkqa::MpTestResult r = mkqa::parseMpTestOutput(job.output, job.exitCode);
        failed += !r.passed;
        std::printf("mp_test %s\n", r.line.c_str());
    }
    std::fflush(stdout);
    return failed ? 1 : 0;
}

int makeScenario(const std::string& projectArg, const std::string& name) {
    mkqa::Project project;
    if (!openProject(projectArg, project)) return 1;
    const std::string headless = mkqa::headlessExe(project);
    for (const mkqa::Entry& e : mkqa::listEntries(mkqa::gameFolder(project.name))) {
        if (e.name != name) continue;
        mkqa::Report report;
        mkqa::loadReport(e, report);
        std::string path, error;
        if (headless.empty()) error = "the game's headless executable isn't built";
        else if (mkqa::writeScenarioFromReport(report, project, path, error)) {
            const mkqa::tool::Runner::Job job = runNow(mkqa::scenarioArgs(headless, path, true));
            const mkqa::ScenarioResult r = mkqa::parseScenarioOutput(job.output, job.exitCode);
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
int printList(const std::string& projectArg) {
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
    for (const mkqa::Entry& e : mkqa::listEntries(folder)) {
        mkqa::Report r;
        mkqa::loadReport(e, r);
        std::printf("%s %s", mkqa::kindName(e.kind), e.name.c_str());
        if (!r.error.empty()) std::printf(" error: %s", r.error.c_str());
        if (r.recording.valid) std::printf(" players %u ticks %u", r.recording.players, r.recording.ticks);
        if (!r.value("tick").empty()) std::printf(" tick %s", r.value("tick").c_str());
        if (!r.value("note").empty()) std::printf(" note \"%s\"", r.value("note").c_str());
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
    std::string makeScenarioArg;
    for (int i = 1; i < argc; ++i) {
        if (common.take(i, argc, argv)) continue;
        if (std::strcmp(argv[i], "--project") == 0 && i + 1 < argc) project = argv[++i];
        else if (std::strcmp(argv[i], "--list") == 0) list = true;
        else if (std::strcmp(argv[i], "--run-tests") == 0) runTestsArg = true;
        else if (std::strcmp(argv[i], "--tests") == 0) testsPage = true;
        else if (std::strcmp(argv[i], "--mp-test") == 0) mpTest = true;
        else if (std::strcmp(argv[i], "--make-scenario") == 0 && i + 1 < argc) makeScenarioArg = argv[++i];
        else if (std::strcmp(argv[i], "--version") == 0) {
            std::printf("MkQA %s\n", MKQA_VERSION);
            return 0;
        }
    }
    if (list) return printList(project);
    if (runTestsArg) return runTests(project, mpTest);
    if (!makeScenarioArg.empty()) return makeScenario(project, makeScenarioArg);

    mkqa::tool::App app;
    mkkit::SdlAppHooks hooks;
    hooks.start = [&](const mkkit::SdlAppHost& host) {
        app.window = host.window;
        app.iconFont = host.iconFont;
        app.renderer = host.renderer;
        app.languageOverride = common.lang;
        app.init(project, common.select, common.userDir("MealKit QA"));
        app.shell().commandLine(common.commands, common.palette ? common.palette->c_str() : nullptr);
        if (testsPage) app.showTests();
    };
    hooks.frame = [&](double dt) { app.frame(dt); };
    hooks.done = [&] { return app.wantsQuit(); };
    hooks.title = [&] { return app.title(); };
    hooks.stop = [&] { app.shutdown(); };
    // The layout folder keeps the name from before the MkQA rename
    return mkkit::runSdlApp({.title = "MkQA", .width = 1300, .height = 820, .docking = true, .layoutName = "MealKit QA", .iconPng = kAppIconPng, .iconPngSize = sizeof(kAppIconPng)}, common, hooks);
}
