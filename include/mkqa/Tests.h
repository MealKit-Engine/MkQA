#pragma once

// What MkQA runs: a project's scenario tests and the engine's mp_test. No window/ImGui (tests/QaTests.cpp); the tool starts the
// processes (mkkit/Jobs.h). Connects to the engine only through command lines and their output (engine game/Scenario.h, tools/mp_test.ps1):
//   <game>_headless --test <project>/tests/<name>.scenario     → "SCENARIO FAIL <file>:<line> ..." lines, then "SCENARIO ok <file> checks=N"
//                                                                or "SCENARIO FAIL <file> failed=K/N" (exit code 6)
//   --update-expected on a file without checks writes one == check per top-level state value at the last tick
//   powershell -File <engine>/tools/mp_test.ps1 -Exe <game exe> -Headless -Clients N -Ticks T   → "PASS: ..." or "FAIL: ..."
#include "mkqa/Reports.h"

#include <string>
#include <vector>

namespace mkqa {

// Folder whose build/ holds the project's executables: the engine repo for its reference samples (samples/<name>), else the project
// (the engine's ProjectInfo::buildRoot)
std::string buildRoot(const Project& project);
// A built file in a build tree of root: <root>/build/<os>/<config>/<relative> (engine 0.9.13 and later, os = windows, linux, macos),
// else <root>/build/<config>/<relative> (older engines), "" if neither exists
std::string builtFile(const std::string& root, const std::string& config, const std::string& relative);
// bin/<name>_headless[.exe] and bin/<name>[.exe] of the build root's Release tree ("" if not built)
std::string headlessExe(const Project& project);
// The headless game built with memory checkers (engine build.ps1 -Config Sanitize), "" when it isn't built
std::string memoryExe(const Project& project);
// The first line of an AddressSanitizer or UndefinedBehaviorSanitizer report in a run's output, "" when there is none
std::string memoryReport(const std::string& output);
// Sets what the checkers need in the runs started from here (leak reports off: every exit would fail)
void memoryCheckEnvironment();
std::string gameExe(const Project& project, const std::string& backend = {}); // "vulkan": of the Vulkan tree, "" when it isn't built

// A source file of the game or of its engine that changed after exe was built ("" if none): the tests would run the old code. Compared with
// the build tree's .ninja_log, which every build rewrites, so a build clears it even when the exe didn't have to be linked again. A build that
// failed counts as one too
std::string newerSource(const Project& project, const std::string& exe);

// <project>/tests/*.scenario, by name
std::vector<std::string> listScenarios(const Project& project);

struct ScenarioResult {
    enum class State { NotRun, Running, Passed, Failed };
    State state = State::NotRun;
    uint32_t checks = 0;               // checks in the file (ok: all passed)
    uint32_t failed = 0;
    std::vector<std::string> failures; // "SCENARIO FAIL <file>:<line> ..." lines without the prefix
    std::string output;                // the whole output
    double seconds = 0.0;              // how long it ran
};
// From the process output and exit code. No SCENARIO line (crash, missing scene) is a failure with the output as the reason
ScenarioResult parseScenarioOutput(const std::string& output, int exitCode);
// The same for a finished run. timedOut: the limit in seconds when it was ended by it, else 0
ScenarioResult scenarioResult(const std::string& output, int exitCode, double seconds, unsigned timedOut);
std::vector<std::string> scenarioArgs(const std::string& headless, const std::string& scenario, bool updateExpected);
// A run that takes longer hangs and is ended (seconds). mp_test ends its own games first, so its limit is only for when that fails
inline constexpr unsigned kScenarioTimeout = 600;
// One mp_test: a host and clients, over a network with these faults (engine tools/mp_test.ps1 -Lag -Jitter -Loss)
struct MpCase {
    uint32_t clients = 3, ticks = 900;
    uint32_t lag = 0, jitter = 0; // ms
    double loss = 0.0;            // %
};
std::string mpCaseName(const MpCase& c); // "mp_test", "mp_test [clients 1, lag 80]": what differs from the default
unsigned mpTestTimeout(const MpCase& c);
std::string timeoutMessage(unsigned seconds); // the failure line of such a run

// Scenario test from a report's recording: tests/<kind>_<name>.rec + tests/<kind>_<name>.scenario (inputs, ticks to the report's tick,
// scene) without checks; running it with --update-expected then writes the checks. A file of that name is refused
bool writeScenarioFromReport(const Report& report, const Project& project, std::string& scenarioPath, std::string& error);

struct MpTestResult {
    bool done = false;
    bool passed = false;
    std::string line;   // the PASS/FAIL line
    std::string output;
    double seconds = 0.0;
};

// The results as a JUnit XML file, which CI services show test by test (MkQA --run-tests --junit <file>, [Export Results...])
struct TestCase {
    std::string name; // scenario file name without extension, "mp_test"
    bool passed = false;
    double seconds = 0.0;
    std::string message; // why it failed
    std::string output;
    bool skipped = false; // not run
    bool flaky = false;   // passed, but not at the first try
};
TestCase testCase(const std::string& scenario, const ScenarioResult& result); // scenario: its path
TestCase testCase(const MpTestResult& result);
std::string junitXml(const std::string& suite, const std::vector<TestCase>& cases);
MpTestResult parseMpTestOutput(const std::string& output, int exitCode);
MpTestResult mpTestResult(const std::string& output, int exitCode, double seconds, unsigned timedOut); // like scenarioResult
std::vector<std::string> mpTestArgs(const Project& project, const MpCase& c);

} // namespace mkqa
