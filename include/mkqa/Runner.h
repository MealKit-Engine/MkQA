#pragma once

// Runs tests: several at once, again after a failure (one that then passes is flaky, not failed), many times over or for a while (soak),
// with random input, and mp_test over a matrix of players and network faults. No window/ImGui.
// Runs of one test are also compared with each other: the game writes a state hash per tick (--hash-log), and the same input must give the
// same ones. Two that differ are a failure even when every check passes, because in multiplayer that is a desync.
#include "mkqa/Performance.h"
#include "mkqa/Pictures.h"
#include "mkqa/Scenarios.h"
#include "mkqa/Tests.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace mkqa {

struct BuildRecord;

enum class TestState { NotRun, Running, Passed, Flaky, Failed };
const char* testStateName(TestState state); // "passed", "flaky", ...

inline constexpr unsigned kPictureTimeout = 180; // seconds for one shot

struct TestResult {
    std::string id;   // TestItem::id, mpCaseName, "random [seed 3]"
    std::string file; // the project's scenario, "" for mp_test
    TestState state = TestState::NotRun;
    uint32_t checks = 0, failed = 0; // of the run shown
    std::vector<std::string> failures; // of the first run that failed
    std::string output;                // of that run, else of the last one
    double seconds = 0.0;              // of one run, on average
    unsigned runs = 0, failedRuns = 0;
    PerfRun perf;             // of a performance test: the middle of its runs
    std::string perfSettings; // PerfTest::settings
    std::string needs;        // a MealKit tool it can't run without, that isn't installed (then: not run, not failed)
    std::string build; // the game's "version X, commit Y, simulation Z, group" from its output, "" when it didn't say
    bool ended() const { return state == TestState::Passed || state == TestState::Flaky || state == TestState::Failed; }
};
TestCase testCase(const TestResult& result);

struct RunTask {
    std::string id, file;
    std::string ran; // the file in the command line when it isn't the project's own (a variant): failures name the project's
    std::vector<std::string> args;
    unsigned timeoutSeconds = kScenarioTimeout;
    bool multiplayer = false; // mp_test: alone, because it uses a port, a log folder and most of the PC
    unsigned retries = 0;     // more tries after a failure. Not together with repeat or soak, which look for the failures
    unsigned repeat = 1;
    double soakSeconds = 0.0; // again and again until this much time went by
    std::string hashFolder;   // where the hash logs go while the runs are compared; "" compares nothing
    bool random = false;      // the first run writes the checks, the files stay only when it fails
    bool alone() const { return multiplayer || perf; }

    // A performance test: before gives the numbers of the last builds on that PC
    std::shared_ptr<const PerfTest> perf;
    std::function<std::vector<PerfValues>(const std::string& pc)> before;
    // A picture test
    std::shared_ptr<const Shot> shot;
    std::string drawn; // the file the program writes: moved to picture
    std::string picture, approved, difference; // the files: what is drawn, what it should look like, where it doesn't
    // An old-save test: the names of the files the game has to load ("progress.save"), from a copy of the case
    std::vector<std::string> saves;
    std::string saveCase, saveCopy; // tests/saves/<case>, and the copy the game reads and writes
    bool screens = false; // MkUI --layout-check
    std::string needs;    // set with the error: the MealKit tool that is missing
};
struct RunSettings {
    unsigned retries = 0, repeat = 1;
    double soakSeconds = 0.0;
    unsigned timeoutSeconds = 0; // 0: the usual ones
    bool coverage = false;        // the same with the build that counts which lines run (coverageExe)
    bool memoryCheck = false;     // scenarios and random input with the memory-checked build (memoryExe); the other kinds don't run
};
// error: the item can't run (its recording is missing). It still makes a task's result, a failure
bool scenarioTask(const Project& project, const std::string& headless, const TestItem& item, const RunSettings& settings, RunTask& out, std::string& error);
bool perfTask(const Project& project, const TestItem& item, const std::vector<BuildRecord>& builds, const RunSettings& settings, RunTask& out, std::string& error);
bool pictureTask(const Project& project, const TestItem& item, const RunSettings& settings, RunTask& out, std::string& error);
bool saveTask(const Project& project, const TestItem& item, const RunSettings& settings, RunTask& out, std::string& error);
// "" when the game loaded every file of the case without problems, going by what it printed
std::string saveProblem(const std::vector<std::string>& files, const std::string& output, int exitCode);
bool screenTask(const Project& project, const TestItem& item, const RunSettings& settings, RunTask& out, std::string& error);
// What MkUI --layout-check printed: screens checked and failed, and "<file>: <node>: <problem>" lines. false: it didn't end its work
bool parseScreenCheck(const std::string& output, uint32_t& screens, uint32_t& failed, std::vector<std::string>& problems);
// Any of the five kinds. builds: the results so far (History.h)
bool itemTask(const Project& project, const TestItem& item, const std::vector<BuildRecord>& builds, const RunSettings& settings, RunTask& out, std::string& error);
RunTask mpTask(const Project& project, const MpCase& c, const RunSettings& settings);
std::vector<double> numberList(const std::string& text); // "0, 80 120"
// Every combination, at most kMaxMatrix
std::vector<MpCase> mpMatrix(uint32_t ticks, const std::vector<uint32_t>& clients, const std::vector<uint32_t>& lag, const std::vector<uint32_t>& jitter, const std::vector<double>& loss);
inline constexpr size_t kMaxMatrix = 256;

// Random input: every player holds random buttons and directions, new ones every now and then. Finds crashes, hangs and ticks that don't
// come out the same twice
struct RandomInput {
    uint64_t seed = 1; // of the input and of the world
    uint32_t players = 1, ticks = 1800;
    std::string scene;
};
std::string randomName(const RandomInput& input); // the id: "random [seed 3, players 2]"
std::vector<uint8_t> randomRecording(const RandomInput& input); // MKINPUT1, the same bytes for the same settings
bool randomTask(const Project& project, const std::string& headless, const RandomInput& input, const RunSettings& settings, RunTask& out, std::string& error);

// The first tick two hash logs ("<tick> <hash>" lines) don't agree on, -1 when they do. A log that ends early is compared as far as it goes
long long firstDifference(const std::string& a, const std::string& b);

// One task on this thread. progress: after every run but the last
TestResult runTask(const RunTask& task, const std::function<bool()>& stopRequested, const std::function<void(const TestResult&)>& progress = {});

// The state's fields a check can name, with their values as a check writes them, after the tick of a scenario: from the solo bot's run, or from its
// recording. folder: the one the scenario is in, where its recording is looked for
struct StateFields {
    std::vector<std::pair<std::string, std::string>> list;
    std::string build; // like TestResult::build
    std::string error; // why the list is empty
};
StateFields readStateFields(const Project& project, const std::string& headless, const ScenarioDoc& doc, const std::string& folder, uint32_t tick);

std::string askBuild(const std::string& headless); // TestResult::build from the game itself: runs one tick of it

unsigned usualJobs(); // half the cores, 1 to 8: a game brings threads of its own

class Runner {
public:
    ~Runner();
    // Behind what is waiting already. jobs: how many at once, 0 for usualJobs
    void add(std::vector<RunTask> tasks, unsigned jobs);
    void stop(); // ends the running ones and drops the rest: they come back as not run
    std::vector<TestResult> take(); // what is new since the last call: started, in between, finished
    size_t left() const; // waiting and running
    void wait();

private:
    void loop();
    mutable std::mutex m_mutex;
    std::condition_variable m_wake, m_idle;
    std::deque<RunTask> m_waiting;
    std::vector<TestResult> m_news;
    std::vector<std::thread> m_threads;
    size_t m_running = 0, m_jobs = 0;
    bool m_alone = false, m_quit = false;
    std::atomic<unsigned> m_stops{0};
};

} // namespace mkqa
