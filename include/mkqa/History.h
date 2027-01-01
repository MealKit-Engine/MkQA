#pragma once

// Results kept per build, as text: one file for each build of the game in the results folder,
//   @format qa-results 1
//   build <version> <commit> <build id>     name of the build ("0.3.0 c6ea04d 1f2e3d4c")
//   system clang-x64                        compiler and processor, as the game says it
//   first / last <date>
//   test <state> <seconds> <runs> <failed runs> <date>\t<id>\t<message>     the last result of each test, runs counted together
//   perf <ok | failed | accepted> <date>\t<id>\t<PC>\t<settings>\t<frame=8.25 p99=9.1 ...>     the numbers of a performance test, per PC
//        [\t<count ms usual frame at name>|...]                                                             then: where its hitches went
// The folder is "results" of qa/settings.txt (a share, or in the repository), else qa-results in the game's user folder on this PC.
#include "mkqa/Runner.h"

#include <string>
#include <vector>

namespace mkqa {

struct TestRecord {
    std::string id;
    TestState state = TestState::Passed;
    double seconds = 0.0;
    unsigned runs = 0, failedRuns = 0;
    std::string date;
    std::string message; // the first line of why it failed
};
struct PerfRecord {
    std::string id, pc, settings, date;
    PerfValues values;
    bool failed = false;
    bool accepted = false; // somebody said that these numbers are right: from here on they are the usual ones
    std::vector<HitchSystem> blamed; // which parts of the game its hitches went into (PerfRun::blamed)
};
struct BuildRecord {
    std::string file;
    std::string version, commit, id;
    std::string system, first, last; // dates
    std::vector<TestRecord> tests;   // by id
    std::vector<PerfRecord> perf;
    std::string label() const;       // "0.3.0 c6ea04d", with the build id when that says more
    const TestRecord* find(const std::string& test) const;
};
// The build that made these results: from the game's output (TestResult::build) and the program's build id (Symbols.h fileBuildId)
BuildRecord buildOf(const std::string& buildLine, const std::string& headless);

std::string resultsFolder(const Project& project, const QaSettings& settings);
inline constexpr size_t kKeptBuilds = 200; // in the user folder; a folder named in the settings keeps all
// Into the file of that build, on top of what it has. Another PC may do the same for another system at the same time: that is another file
bool keepResults(const std::string& folder, const BuildRecord& build, const std::vector<TestResult>& results, size_t keep, std::string& error);
std::vector<BuildRecord> readResults(const std::string& folder); // oldest first

// The numbers a performance test is compared with: of the last builds on that PC with the same settings that passed, back to the ones that were
// accepted. now: the id of the build that is measured, which doesn't count unless its numbers were accepted
std::vector<PerfValues> perfBefore(const std::vector<BuildRecord>& builds, const std::string& now, const std::string& id, const std::string& pc, const std::string& settings);
// The last numbers of that test become the usual ones, and the test passes where only the comparison failed it
bool acceptPerf(const std::string& folder, const std::string& id, std::string& error);

// One performance test over the builds, on one PC with the settings it has now: what a chart shows
struct PerfSeries {
    std::string id, pc;
    struct Point {
        const BuildRecord* build = nullptr;
        const PerfRecord* perf = nullptr;
    };
    std::vector<Point> points; // oldest first
    bool has(const PerfMetric& metric) const;
    bool failed(size_t point, const PerfMetric& metric, const PerfTest& test) const; // the run failed, and this value had a part in it
};
std::vector<PerfSeries> perfSeries(const std::vector<BuildRecord>& builds, const std::string& id = {}); // "": all of them. Points into builds

// What became of each test, against the last build before that ran it (of the same system)
struct TestChange {
    enum class Kind { Broke, Fixed, StillFailing, Flaky, New, Same };
    Kind kind = Kind::Same;
    std::string id;
    std::string since;   // label of the build before; for a failing test the last one it passed in, "" when it never did
    std::string message;
    double seconds = 0.0, before = 0.0; // before: the usual time in the builds before, 0 when not known
    bool slower() const { return before > 0.0 && seconds > before * 2.0 && seconds > before + 1.0; }
};
std::vector<TestChange> compareBuilds(const std::vector<BuildRecord>& builds, size_t index); // what broke first
const char* changeName(TestChange::Kind kind); // "broke", "fixed", "still failing", ...

// One page without anything around it (no scripts, no links): the last build, what changed, every test over the last builds, and charts of the
// performance tests. tests: for the budgets
std::string htmlReport(const std::string& game, const std::vector<BuildRecord>& builds, const std::vector<PerfTest>& tests = {}, size_t lastBuilds = 30);

} // namespace mkqa
