# MkQA

A QA tool for games made with the [MealKit engine](https://github.com/MealKit-Engine/MealKit). It shows a game's bug reports, crash reports and replays in one list and opens any of them in MkEditor, which plays the recording and pauses where the report was made. It also runs the project's scenario tests and the engine's multiplayer test, and turns a report into a scenario test.

> **Beta (v0.x).** MealKit is under active development: APIs and file formats may change between versions, and projects are moved forward with the upgrade tool. Feedback and bug reports are welcome.

C++20, SDL3 + Dear ImGui (the same framework as MkAudio and MkManager). MIT license.

## What it reads

The game writes these files into its per-game user folder (`%LOCALAPPDATA%\<project name>` on Windows). MkQA only reads them and does not link the engine. A report that was packed again by another program (compressed, or inside a folder) is read too.

| Folder | File | Made by |
|---|---|---|
| `bugreports/` | `YYYY-MM-DD_HH-MM.zip`: `info.txt`, `log.txt`, `screenshot.png`, `replay.rec` | F9 in the game |
| `crash/` | `YYYY-MM-DD_HH-MM.zip`: `info.txt`, `crash.txt`, `log.txt`, `crash.dmp`, `replay.rec` | the next run after a crash |
| `replays/` | `YYYY-MM-DD_HH-MM.rec` | every finished match (project setting `keepReplays`) |

## Screen

- **Project**: the one from `--project`; without it, a start screen with the suite's recent projects (the shared MealKit user folder, read with [mkcontract](https://github.com/MealKit-Engine/MealKit-Contract)) and [Open folder...]. The project menu at the right of the menu bar switches projects and opens this one in the editor or another tool. A project opened here joins the recent list.
- **Status bar**: failed tests, the selected file, and how many reports and tests there are.
- **List**: newest first, with filters for kind and a search over note, scene and versions. New reports appear while the game runs. Reports are read in the background, so the window never waits for a big one or a slow disk.
- **The same crash** is one row with its count, shown as its newest report (**Group crashes**; a search looks at every report). On Windows the place comes from `crash.dmp`: the program and the offset in it, compared within one build. An abort, or a system without dumps, is compared by the log's last error line just before the crash. A crash inside a Windows library or a bare signal says too little and is never grouped.
- **Detail**: the crash's reason and the other times it came, note, `info.txt` values, recording length and seed, screenshot, crash text, log with a line filter.
- **Buttons**:
  - **Open in Editor**: runs `<engine>\build\<os>\Editor\bin\MkEditor.exe --project <project> --replay <file>`. Double-clicking a list row does the same. The engine reads only the zips it wrote, so the editor gets a copy (in the temp folder) of a report that was packed again.
  - **Copy Info**: copies the report info as text for an issue tracker.
  - **Show File**: opens the folder that holds the file.
  - **Save as Scenario**: copies the recording to the project's `tests/<kind>_<name>.rec` and writes `tests/<kind>_<name>.scenario` that runs to the report's tick. The game's headless build then fills in one `==` check per top-level state value (`--update-expected`); keep the checks that show the bug.
  - **Delete**: removes the file.
- **A crash of a suite tool** (MkFx, MkUI, MkAudio, MkRender or MkQA itself): the tool says so at its next start, and a click on that notice shows the report here with the tool's version, the place and the stack. The report stays on this computer; nothing is sent.
- **Tests page**: the project's `tests/*.scenario` with **Run All**, run one (double-click), **Update Expected**, the failed checks, the file and the output. **Export Results...** writes the results as a JUnit XML file (a test that did not run is marked skipped). When the game's or the engine's code changed after the last build, the page says so and names a changed file: the tests would run the old game. **Run mp_test** runs the engine's `tools/mp_test.ps1` headless with the chosen clients and ticks. Everything on this page runs in the background, one after the other, with its time and [Stop]. Both need the game's Release build (`build\<os>\Release\bin\<name>_headless.exe`, `<name>.exe`; for the engine's reference samples, the engine's build folder).

## Build

```bat
build.bat            :: build\windows\bin\MkQA.exe + tests
build.bat install    :: also copy to %LOCALAPPDATA%\MealKit\tools\qa (the editor's [Tools] menu finds it)
```

Other systems: `cmake -S . -B build/linux -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build/linux && ctest --test-dir build/linux` (`build/<os>`: `linux`, `macos`).

Command line: `MkQA [--project <folder>] [--select <report name>] [--file <file>] [--tests] [--lang ko|en]`. `--file` shows one recording (`.rec`) or report (`.zip`) from anywhere: relative to the project's `assets/` or to the project, or a full path; without `--project` the project is the one the file is in. Without a window: `--list` prints the reports (with each crash's reason and how often it came; with `--file` only that file), `--run-tests [--mp-test] [--junit <file.xml>] [--timeout <seconds>]` runs the scenarios (and mp_test), exits with 1 on a failure and can write the results as JUnit XML for a CI service (a scenario that takes longer than 600 s, or the given time, is ended and fails; an old build gives a warning), `--make-scenario <report name or file>` does Save as Scenario.

## Working on it

- It doesn't link the engine: it reads only the files a game writes and starts the editor, the game's headless build and `tools/mp_test.ps1` by command line.
- The file formats copy the engine's (`core/Zip.cpp`, `game/InputRecord.cpp`, `game/BugReport.cpp`, `game/ProjectSettings.cpp`) and the test runs read its output lines (`SCENARIO ok/FAIL`, `PASS:`/`FAIL:`); when the engine changes one, `src/Reports.cpp` or `src/Tests.cpp` and their tests change with it.
- The user folder and project lists come from [MealKit-Contract](https://github.com/MealKit-Engine/MealKit-Contract) (`third_party/mkcontract`). SDL and Dear ImGui stay at the same versions as MkAudio and MkManager.
- The look, widgets, strings and the suite language come from [MkKit](https://github.com/MealKit-Engine/MkKit) (`third_party/mkkit`, the same code as the other suite tools). Change them there and copy a tag in with its `tools/vendor.ps1`.
- Every action is in one command table: Ctrl+P opens the command palette, F1 lists the shortcuts (click one to change it; kept in `shortcuts.txt` in the app's folder), and `--command <name>` / `--palette <text>` drive them from the command line.
- Data is in `src/` (no window, under test: `build\windows\mkqa_tests.exe`), the screen in `tool/`. Screen text is English in `tr("...")` with Korean in `src/Strings.cpp`; the tests catch missing entries.
- Contributing: see the [MealKit contributing guide](https://github.com/MealKit-Engine/.github/blob/main/CONTRIBUTING.md).

## Third-party code

| Folder | What | License |
|---|---|---|
| `third_party/SDL` | SDL 3 | zlib |
| `third_party/imgui` | Dear ImGui (docking) | MIT |
| `third_party/stb` | stb_image (its deflate reader) | MIT or public domain |
| `third_party/mkcontract` | MealKit tool contract library | MIT |
| `third_party/mkkit` | MealKit tool kit (theme, widgets, strings) | MIT |
| `third_party/fluent-icons` | Fluent UI System Icons (icon font) | MIT |
| `third_party/pretendard` | Pretendard (UI font) | OFL-1.1 |
