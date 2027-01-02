# MkQA

A QA tool for games made with the [MealKit Engine](https://github.com/MealKit-Engine/MealKit). It shows a game's bug reports, crash reports and replays in one list and opens any of them in MkEditor, which plays the recording and pauses where the report was made. It keeps what a team decides about them, runs and edits the project's tests, turns a report into a test, and shows what broke since the last build. Performance tests watch how fast the game is, picture tests what it looks like, and the dumps of a multiplayer desync are compared here.

> **Beta (v0.x).** MealKit is under active development: APIs and file formats may change between versions, and projects are moved forward with the upgrade tool. Feedback and bug reports are welcome.

C++20, SDL3 + Dear ImGui (the same framework as MkAudio and MkManager). MIT license.

## What it reads

The game writes these files into its per-game user folder (`%LOCALAPPDATA%\<project name>` on Windows). MkQA does not change them and does not link the engine. A report that was packed again by another program (compressed, or inside a folder) is read too.

| Folder | File | Made by |
|---|---|---|
| `bugreports/` | `YYYY-MM-DD_HH-MM.zip`: `info.txt`, `log.txt`, `screenshot.png`, `replay.rec` | F9 in the game |
| `crash/` | `YYYY-MM-DD_HH-MM.zip`: `info.txt`, `crash.txt`, `log.txt`, `crash.dmp`, `replay.rec` | the next run after a crash |
| `replays/` | `YYYY-MM-DD_HH-MM.rec` | every finished match (project setting `keepReplays`) |
| `desync/` | `desync_<seed>_t<tick>_p<player>.txt` | every player of a match that is no longer the same everywhere; during development in the project's `build/desync/` |

## Screen

- **Project**: the one from `--project`; without it, a start screen with the suite's recent projects (the shared MealKit user folder, read with [mkcontract](https://github.com/MealKit-Engine/MealKit-Contract)) and [Open folder...]. The project menu at the right of the menu bar switches projects and opens this one in the editor or another tool. A project opened here joins the recent list.
- **Status bar**: failed tests, the selected file, and how many reports and tests there are.
- **List**: newest first, with filters for kind and a search over note, scene and versions. New reports appear while the game runs. Reports are read in the background, so the window never waits for a big one or a slow disk.
- **The same crash** is one row with its count, shown as its newest report (**Group crashes**; a search looks at every report). It is recognized by the innermost functions of the game in the call stack, also across builds and systems; without symbols by their offsets, within one build. A report of an engine before 0.9.66 has no stack: then the place comes from `crash.dmp`, or an abort from the log's last error line. A bare signal says too little and is never grouped.
- **Detail**: the crash's reason and the other times it came, note, what is known about it, `info.txt` values, recording length and seed, screenshot, call stack with functions and lines, crash text, log with a line filter.
- **What we know**: status (new, open, fixed, closed), the version with the fix, owner, issue, a note and attached files (a picture, a video, a save). For a crash that came several times it counts for all of them. When a crash that was fixed comes from that version or a later one, its row says **came back**. **Done** hides what is fixed or closed.
- **Buttons**:
  - **Open in Editor**: runs `<engine>\build\<os>\Editor\bin\MkEditor.exe --project <project> --replay <file>`. Double-clicking a list row does the same. The engine reads only the zips it wrote, so the editor gets a copy (in the temp folder) of a report that was packed again.
  - **Open at Tick**: the editor goes to that tick of the recording as fast as it can and pauses (engine 0.9.75).
  - **Copy Info**: copies the report info as text for an issue tracker.
  - **Show File**: opens the folder that holds the file.
  - **Save as Scenario**: copies the recording to the project's `tests/<kind>_<name>.rec` and writes `tests/<kind>_<name>.scenario` that runs to the report's tick. The game's headless build then fills in one `==` check per top-level state value (`--update-expected`); keep the checks that show the bug.
  - **Report as Issue...**: title and text from the report, to look over first. **Open in Browser** opens GitHub's form filled in; **Make Issue** (when GitHub's `gh` is installed) makes it as the account signed in there and links it to the report.
  - **Send to Shared Folder**: a copy for the others (below).
  - **Open Dump in Debugger**: `crash.dmp` (Windows) with the program and symbols of its build beside it.
  - **Delete**: moves the report and what belongs to it to the system's trash.
- **A desync** is one row, however many players' dumps there are, also when they come from several PCs through the shared folder. Its name is the first thing that differs (`slots[1].falls at tick 812`). The detail lists every state field and body that differs with each player's value; with three dumps or more the player who is alone is red. **Open in Editor** plays the recording of that match (found by its seed among the replays and reports) at that tick.
- **A crash of a suite tool** (MkFx, MkUI, MkAudio, MkRender or MkQA itself): the tool says so at its next start, and a click on that notice shows the report here with the tool's version, the place and the stack. The report stays on this computer; nothing is sent.
- **Tests page**: the project's `tests/*.scenario`, all, those of a suite or tag, or those that match a word. **Run All** runs the shown ones, several at once; the gear sets how many, how often a failed one runs again, repeats and soak minutes. When the game's or the engine's code changed after the last build, the page says so and names a changed file: the tests would run the old game. **Export Results...** writes a JUnit XML file (a test that did not run is marked skipped). Everything runs in the background, with its time and [Stop]. It needs the game's Release build (`build\<os>\Release\bin\<name>_headless.exe`, `<name>.exe`; for the engine's reference samples, the engine's build folder).
  - **Flaky**: failed first, passed on another try. It doesn't fail the run, but it stays visible in the list and the history.
  - **Not the same twice**: runs of one test (retries, repeats, soak) are compared tick by tick. The same input with another result is a failure, even when every check passes: in multiplayer it would be a desync.
  - **Random input**: every player holds random buttons, new ones every now and then. Fails when the game crashes, hangs or doesn't come out the same twice. The failing recording stays in `build/mkqa/random/`; the seed gives the same input again.
  - **Multiplayer test**: the engine's `tools/mp_test.ps1` for every combination of clients, lag, jitter and loss.
- **A test**: its scene, seed, recording, ticks, tags and checks, edited in place with undo; **...** beside a field lists the game's state with its values at that tick, also of a recording. **Update Expected** rewrites the `==` values. **Builds** shows how it went in every build so far.
- **New Test...** adds a gameplay test (a scenario with a length, seed, scene and recording or the bot, then its checks), or a picture or a performance test (below) with a name, a tick, a scene or a camera.
- **When a test fails**, the failing check is marked with the value the game had, and **Open at Tick** plays the test in the editor up to it (a test the bot plays is recorded first). The list keeps each test's last outcome over a restart, marked "older build" when the code changed since.
- **Run** on a game that isn't built offers **Build and Run**; **Build Log** shows the build's output. A test that misses MkUI or MkRender "can't run" (not failed in the window) and has an **Install** button.
- **A performance test** plays the game's `--benchmark` match, by default three times, and takes the middle of each value: frame time, the 1% worst frames, tick time, GPU time, memory, load time. It fails over a budget, or when a value is 20% more than usual. Usual is the middle of the last five passing builds on the same PC with the same settings; other PCs are never compared. **Accept as Usual** starts from the last numbers, for a game that does more on purpose. A chart per value shows the builds. The last run is also shown frame by frame, with its **hitches** (frames over twice the usual one and 8 ms over it) counted; `budget hitches 3` fails a run with more. This needs module game 0.2.94. With module game 0.2.115 it also says **which part of the game took the time** in the hitches: each registered system (`game.compose`), each `MEALKIT_ZONE` of the game's code and the engine's own parts, with its milliseconds beside what it takes in a normal frame (in the window, in `--run-tests` and in the HTML report; a missed `hitches` budget names the worst one). These tests run one at a time.
- **A picture test** draws a shot and compares it with the approved picture in `tests/golden/`: side by side, with a slider, or only the difference. **Approve Picture** makes the last one the right one, **Approve All New Pictures** (Tests menu) every one that differs. The game draws its own shots with `--fixed-fps` (engine 0.9.75), so nothing depends on how fast the PC is; MkRender draws the shots of a scene. On Windows a second MkRender or game build with Vulkan gets its own tests, `picture <name> [vulkan]`.
- **An old save test** keeps saves from earlier versions of the game loading. Put the `.save` files of a version in `tests/saves/<name>/` (they are in the `saves` folder of the game's user folder; other files beside them, such as settings, are copied too). The game runs for two seconds on a copy and fails when it never loads a file, reports a problem with one (an unknown field, or a save from a newer version) or ends with an error. It needs module game 0.2.90 or newer.
- **A screen check** has MkUI lay out every screen of the game, in each resolution and language, and again with stand-in texts a third longer. It fails on a text that is cut or runs over the edge of the screen. No screen or GPU is needed. A text that is meant to be like that gets a line in `art/ui/checks.txt`.
- **Balance runs** (`--balance 500`) play bot matches with the game's Release build, one on each core, and write `build/mkqa/balance.html`: how long rounds take, who wins them, the win rate of each choice players start with, how often each kind of event happens (and which never do), and the state's numbers at the end of a match. The matches are repeatable: the same seeds give the same report. Events and state need no code in the game; rounds need `Headless::round` and choices one line, `using LoadoutType = Loadout;`. Needs module game 0.2.120. With `--tuning` a second tuning file plays the same seeds beside the first, and `--schedule 03:00 --balance 2000 --build` runs it every night. Bots don't play like people: the numbers show what the rules do when nobody plays well, not whether the game is fun.
- **A daily run** needs no one there: `--schedule 03:00` hands the run to the Task Scheduler (Windows) or cron, with the options given beside it. The results go to the build history as usual, and a report of the last one to `build/mkqa/scheduled.html`. It does not build the game first. On Linux, tests that need a screen don't run from cron.
- **Checklists**: what people check by hand, with who found what in which build.
- **Build first** (in the run settings) builds the game with the engine's build script before every run; **Build the Game** appears when the build is older than the code or there is none.
- **Find the Change**: on a failing test, MkQA builds earlier commits in a copy of the repository (`git worktree` under `build/mkqa/bisect`; your files aren't touched), runs the test as it is now on each, and names the commit that broke it. It starts at the last commit the test passed in, and without one it goes 1, 2, 4, 8 ... commits back. A commit that doesn't build is stepped over. It needs a game with its own build (not a sample inside the engine) in a git repository; **Search the Engine** (`--engine`) goes through the engine's commits instead, with the game as it is now; it covers the engine's kernel and build files, while modules copied into the game are part of the game's own history. It needs the engine as a git checkout.
- **Mute...**: a known failure that doesn't fail the run while somebody works on it, for 14 days unless said otherwise. It still runs and shows what it found.
- **Code coverage** (Build History, **Measure Coverage**, or `--run-tests --coverage --build`): which lines of the game's own code the scenarios and random input ran, per file, the least covered first, and a page with every line marked. Linux and macOS, with LLVM's `llvm-cov` and `llvm-profdata` and clang's profile runtime (Ubuntu: `llvm` and `libclang-rt-18-dev`).
- **Reports by game version** (Build History): crashes, the places they happen, the places no older version had, bug reports and desyncs.
- **Build History**: what broke, was fixed or got slower in the last build, and every test over the builds. **Export Build History...** writes it as one HTML page.

## Files of a project

They belong into version control; none of them has to exist.

`qa/settings.txt`:

```
@format qa-settings 1
# reports of several PCs, <name>@<PC>/ for each (File > Shared Report Folder...)
sharedReports //server/qa/mygame
# where issues go; without it the origin remote
github owner/repo
# more folders like the engine's build/symbols
symbols //server/symbols
# results per build; without it on this PC only
results qa/results
# a suite: tests with one of these tags, without those after a minus
suite quick smoke
suite nightly -manual
# tests at once (0: by the processor), more tries for a failed test
jobs 4
retry 1
```

In a scenario, MkQA's own lines are comments, so the engine runs the file as before:

```
#@ tags smoke net
#@ param seed 1 2 3
```

`param` gives one run per value of `seed`, `scene`, `ticks` or `inputs`; several lines give every combination.

`qa/muted.txt`, written by **Mute...**:

```
@format qa-muted 1
# <test> | <until, or always> | <why>
bot_falls | 2027-01-31 | issue 12
```

`qa/performance.txt`, for performance tests:

```
@format qa-performance 1
run arena scene scenes/arena.scene seconds 10
run menu_heavy seconds 5 size 1920x1080 quality 2 runs 5
# for every run, or for one: frame, p99, worst, tick, gpu (ms), memory, gpumemory (MB), load (ms), allocations, hitches
budget frame 16.6
budget arena memory 800
# how much more than usual fails, in percent (20; 0: only the budgets)
slower menu_heavy 30
```

`tests/golden/shots.txt`, for picture tests, with the approved `<name>.png` beside it (`<name>@macos.png` where one system draws it differently):

```
# a scene from a fixed camera, drawn by MkRender: <name> <scene> x y z yaw pitch [pbr|toon|unlit]
arena scenes/arena.scene 0 6 -14 0 -20
# the game at a tick; the bot plays, or a recording from tests/
game start tick 2s seed 1 size 1280x720
game goal tick 540 inputs goal.rec
# its menus after so many frames, with buttons pressed on the way
game settings frame 120 press 60:settings
# how far a color may be off (of 255) and how much of the picture may be (percent); parts that are never the same
tolerance 8 0.5
tolerance settings 2 0.1
ignore settings 1040 680 240 40
```

Graphics cards draw a little differently, so pictures are best approved on the PC (or CI machine) that compares them.

`qa/checklists/<name>.txt` has a `# title`, `## section` lines and `- item` lines. Answers are added to `<name>.results`, one line each. What is known about a report is in `<report>.qa.txt` beside it, attached files in `<report>.files/`.

**Symbols**: every Export of the engine (0.9.66) keeps them in `build/symbols/<build id>/` of the build root. Keep that folder, or copy it to a share, for as long as people play the build. Names that were found once are kept on this PC.

## Build

```bat
build.bat            :: build\windows\bin\MkQA.exe + tests
build.bat install    :: also copy to %LOCALAPPDATA%\MealKit\tools\qa (the editor's [Tools] menu finds it)
```

Other systems: `cmake -S . -B build/linux -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build/linux && ctest --test-dir build/linux` (`build/<os>`: `linux`, `macos`).

Command line: `MkQA [--project <folder>] [--select <report name>] [--file <file>] [--tests] [--lang <code>]`. With `--tests` the Tests page is in front and `--select` names a test. `--file` shows one recording (`.rec`), report (`.zip`) or desync dump (`.txt`) from anywhere: relative to the project's `assets/` or to the project, or a full path; without `--project` the project is the one the file is in.

Without a window:

```
MkQA --list                          the reports, with each crash's place, how often it came and its status
MkQA --show <report>                 one report with its call stack
     --files <folder>                also its screenshot.png, log.txt and replay.rec, there
MkQA --open <report> [--tick <N or 2.5s>]   Open in Editor, or Open at Tick
MkQA --issue <report>                title, text and address of a GitHub issue; sends nothing
MkQA --make-scenario <report>        Save as Scenario
MkQA --fields                        the state's fields a check can name, with their values
     --file tests/<name>.scenario    of that scenario's run: its bot or its recording, scene and seed (else --scene, --seed)
     --tick <N or 2.5s>              after that tick (default 1)
MkQA --write <name>.scenario --from <text file> --project <folder> [--base <text file>] [--dry-run]
                                     tests/<name>.scenario gets that text when the engine could read it (MealKit-Contract,
                                     "Writing asset files"); --undo-write <name>.scenario takes the last one back
MkQA --check --project <folder>      every file of the project: what is wrong whatever the format, then what each installed tool finds in
                                     its own (MealKit-Contract, docs/FORMATS.md), and what the built game finds in its tuning and
                                     game.compose. Exit code 1 on an error. What couldn't be checked is said
     --tool-path <folder>            looks for tools there first (can be repeated)
     --check-all                     also names the files nothing is wrong with
MkQA --run-tests [...]               exit code 1 on a failure
     --test a,b  --tag smoke,-slow  --suite quick          which ones (--test: a part of the name)
     --build                                               builds the game first; a failed build fails the run
     --coverage                                            which lines of the game ran (Linux, macOS)
     --shard 2/4                                           the second quarter of the tests, for four machines
     --notify <webhook address>                            tells a Slack, Discord or Teams channel about failures (or set MKQA_NOTIFY)
     --jobs N  --retry N  --fail-on-flaky  --repeat N  --soak 10m  --timeout <seconds>   (600 s for a scenario)
     --random N [--seed N] [--players N] [--ticks N] [--scene <file>]
     --performance  --pictures  --saves                    these too: they need a screen (xvfb-run on a Linux server).
     --screens                                             texts that don't fit on the screens (MkUI)
MkQA --balance <matches>             bot matches, added up in build/mkqa/balance.html
     --players N  --length 180|3m  --tuning <file>  --seed N  --scene <file>  --jobs N  --build  --html <file>
MkQA --schedule 03:00 --project <folder> [options above]   runs that every day with MkQA closed (--unschedule stops it)
                                                           --tag performance or --test "picture start" runs only those
     --memory-check                                        with the build that stops on memory errors (below)
     --mp-test [--clients 1,3] [--lag 0,80] [--jitter 0,20] [--loss 0,2] [--ticks N]
     --junit <file.xml>  --html <file>  --results <folder>  --no-results
MkQA --bisect <test> [--good <commit>] [--bad <commit>] [--engine]   the commit that broke it
MkQA --health                        reports and crash places by game version
MkQA --mute <test> [--until <date> | always] [--why <text>]     MkQA --unmute <test>
MkQA --approve <name>,... | all      Approve Picture, for the pictures the last run drew
MkQA --accept-performance <name>,... Accept as Usual
MkQA --history [--results <folder>] [--html <file>]        the builds so far, and what broke in the last one
```

**Memory check** (`--memory-check`, or the box in the Tests page's run settings): scenarios and random input run with the headless game of `build.ps1 -Config Sanitize` (`build/<os>/Sanitize`), built with AddressSanitizer (and UndefinedBehaviorSanitizer on Linux and macOS). A bad memory access fails the test, with the checker's line first among the failures. Runs take longer, and their results are not kept in the build history.

A nightly run is a scheduled job of your CI (or the Task Scheduler, cron) with one line; keep the results folder between runs (a share, a cache or a branch):

```
MkQA --project . --run-tests --suite nightly --retry 1 --random 50 --seed %RUN_NUMBER%000 --mp-test --clients 1,3 --lag 0,120 --loss 0,3 --results qa-results --html tests.html --junit tests.xml
```

## Working on it

- It doesn't link the engine: it reads only the files a game writes and starts the editor, the game's headless build and `tools/mp_test.ps1` by command line.
- The file formats copy the engine's (`core/Zip.cpp`, `game/InputRecord.cpp`, `game/BugReport.cpp`, `game/DesyncDump.cpp`, `game/ProjectSettings.cpp`) and the test runs read its output lines (`SCENARIO ok/FAIL`, `PASS:`/`FAIL:`, `BENCHMARK`); when the engine changes one, `src/Reports.cpp`, `src/Symbols.cpp`, `src/Scenarios.cpp`, `src/Runner.cpp` or `src/Tests.cpp` and their tests change with it.
- The user folder and project lists come from [MealKit-Contract](https://github.com/MealKit-Engine/MealKit-Contract) (`third_party/mkcontract`). SDL and Dear ImGui stay at the same versions as MkAudio and MkManager.
- The look, widgets, strings and the suite language come from [MkKit](https://github.com/MealKit-Engine/MkKit) (`third_party/mkkit`, the same code as the other suite tools). Change them there and copy a tag in with its `tools/vendor.ps1`.
- Every action is in one command table: Ctrl+P opens the command palette, F1 lists the shortcuts (click one to change it; kept in `shortcuts.txt` in the app's folder), and `--command <name>` / `--palette <text>` drive them from the command line.
- Data is in `src/` (no window, under test: `build\windows\mkqa_tests.exe`), the screen in `tool/`. Screen text is English in `tr("...")` with the other languages in `strings/<code>.txt`; the tests catch missing lines.
- Contributing: see the [MealKit contributing guide](https://github.com/MealKit-Engine/.github/blob/main/CONTRIBUTING.md).

## Third-party code

| Folder | What | License |
|---|---|---|
| `third_party/SDL` | SDL 3 | zlib |
| `third_party/imgui` | Dear ImGui (docking) | MIT |
| `third_party/stb` | stb_image, stb_image_write (pictures, and the deflate reader) | MIT or public domain |
| `third_party/mkcontract` | MealKit tool contract library | MIT |
| `third_party/mkkit` | MealKit tool kit (theme, widgets, strings) | MIT |
| `third_party/fluent-icons` | Fluent UI System Icons (icon font) | MIT |
| `third_party/pretendard` | Pretendard (UI font) | OFL-1.1 |

## Third-party notices

`THIRD_PARTY_NOTICES.txt` holds the licenses of everything the program links or ships; every package has it. It is written by
`pwsh -NoProfile -File tools/gen_notices.ps1` from `third_party/<lib>/mealkit.txt` and the libraries' own license files, never by hand.
A new library needs that `mealkit.txt`; the `mkqa_notices` test fails without it, or when the file is out of date (also after copying in
another version of MkKit or another library of ours).
