// MkQA executable: SDL3 window + SDL_Renderer + Dear ImGui (same framework as MkAudio/Manager). The actual screen is App.
//   MkQA [--project <MealKit project folder>] [--select <report name>] [--file <.rec or report .zip>] [--lang <code>] [--tests: the Tests panel, --select names a test then]
//        [--frames N --capture <png>]   --file: relative to the project's assets/ or folder, or a full path; it doesn't have to be one of the game's own
//   Without a window (Cli.cpp), for scripts and CI:
//   MkQA --list [--project <folder>] [--file <file>]   the game's reports and replays, with --file only that file
//   MkQA --show <report>    all of one report, a crash with its call stack      MkQA --issue <report>   title, text and address for a GitHub issue
//        [--files <folder>]   with --show: also its screenshot.png, log.txt and replay.rec, there
//   MkQA --open <report> [--tick <N|2.5s>]   the editor plays its recording up to the report's tick, or is at that tick at once, and pauses.
//        Of a desync: the recording of that match, at the first tick that differs
//   MkQA --make-scenario <report>    tests/<kind>_<name>.scenario from a report's recording, checks filled
//   MkQA --fields [--file tests/<name>.scenario] [--scene <file>] [--seed N] [--tick <N|2.5s>]   the state's fields a check can name, with their values
//   MkQA --write <name>.scenario --from <text file> --project <folder> [--base <text file>] [--dry-run]   tests/<name>.scenario gets that text, checked
//        first; --undo-write <name>.scenario --project <folder> [--dry-run] takes the last one back (mkcontract/Write.h); --check-files the same check of all of them
//   MkQA --check [--tool-path <folder>]   every file of the project, through the tools it belongs to; --check-all also names the good ones. Exit code 1 on an error
//   MkQA --run-tests   runs tests/*.scenario; exit code 1 on a failure
//        which:   [--test <part of a name>,...] [--tag smoke,-slow] [--suite <name in qa/settings.txt>]
//        also:    [--performance] the runs of qa/performance.txt   [--pictures] the shots of tests/golden/shots.txt
//                 [--saves] the old saves of tests/saves/<case>/ still load: these three need a screen
//                 [--screens] every screen laid out by MkUI: texts that don't fit, in each language and with longer stand-ins
//                 [--mp-test [--clients 1,3] [--lag 0,80] [--jitter 0,20] [--loss 0,2] [--ticks N]]   every combination
//                 [--random <runs> [--seed N] [--players N] [--ticks N] [--scene <file>]]
//        how:     [--jobs N] [--retry N] [--fail-on-flaky] [--repeat N] [--soak 10m] [--timeout <seconds>]
//   MkQA --schedule 03:00 --project <folder> [the options of --run-tests]   runs that every day, MkQA closed; --unschedule stops it
//        results: [--junit <file.xml>] [--html <file>] [--results <folder> | --no-results]
//   MkQA --approve <picture test>,...              the picture the last run drew is the right one ("all": every one that was drawn)
//   MkQA --accept-performance <performance test>,...   the numbers measured last are the usual ones from now on
//   MkQA --history [--results <folder>] [--html <file>]   the results of the builds so far, and what broke in the last one
//   MkQA --version
#include "App.h"
#include "Cli.h"

#include <mkkit/SdlApp.h>

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <cstdio>
#include <cstring>
#include "kAppIconPng.h" // the app icon PNG (CMakeLists.txt mkkit_embed_file)

int main(int argc, char** argv) {
    mkqa::tool::Cli cli;
    SDL_setenv_unsafe("NO_COLOR", "1", 0); // PowerShell's errors go into the build log and reports: no color codes
    mkkit::CommonArgs common; // --frames, --capture, --lang, --select (mkkit/AppFrame.h)
    bool testsPage = false;
    for (int i = 1; i < argc; ++i) {
        if (common.take(i, argc, argv) || cli.take(i, argc, argv)) continue;
        if (std::strcmp(argv[i], "--tests") == 0) testsPage = true;
        else if (std::strcmp(argv[i], "--version") == 0) {
            std::printf("MkQA %s\n", MKQA_VERSION);
            return 0;
        }
    }
    cli.userDir = common.userDir("MealKit QA");
    if (cli.wanted()) return cli.run();
    if (cli.project.empty() && !cli.file.empty()) cli.project = mkqa::projectAbove(cli.file);

    mkqa::tool::App app;
    mkkit::SdlAppHooks hooks;
    hooks.start = [&](const mkkit::SdlAppHost& host) {
        app.window = host.window;
        app.iconFont = host.iconFont;
        app.renderer = host.renderer;
        app.languageOverride = common.lang;
        app.init(cli.project, common.select, cli.file, common.userDir("MealKit QA"));
        if (!common.commands.empty()) app.finishLoading(); // they act on the picked report
        app.shell().commandLine(common.commands, common.palette ? common.palette->c_str() : nullptr);
        if (testsPage) app.showTests(common.select);
        app.showCrash(host.crashReport);
    };
    hooks.frame = [&](double dt) { app.frame(dt); };
    hooks.done = [&] { return app.wantsQuit(); };
    hooks.still = [] { return true; }; // recordings and pictures move by drawing something else
    hooks.title = [&] { return app.title(); };
    hooks.stop = [&] { app.shutdown(); };
    // The layout folder keeps the name from before the MkQA rename
    return mkkit::runSdlApp({.title = "MkQA", .width = 1300, .height = 820, .docking = true, .layoutName = "MealKit QA", .iconPng = kAppIconPng, .iconPngSize = sizeof(kAppIconPng), .version = MKQA_VERSION}, common, hooks);
}
