#pragma once

// Performance tests: the game's --benchmark (the same bot match every time) against budgets and against the builds before. No window/ImGui.
//   <project>/qa/performance.txt
//     @format qa-performance 1
//     run <name> [scene <file>] [seconds 10] [warmup 3] [seed 1] [size 1280x720] [quality 0-2] [runs 3]
//     budget [<name>] <value> <limit>      frame, p99, worst, tick, gpu (ms), memory, gpumemory (MB), load (ms), allocations, hitches; no name: every run
//     slower [<name>] <percent>            how much slower than usual fails (usual: 20; 0 looks at the budgets only)
// Numbers only compare on the same PC, so they are kept with its processor and graphics card.
#include "mkqa/Reports.h"

#include <string>
#include <utility>
#include <vector>

namespace mkqa {

struct PerfMetric {
    const char* key;
    const char* name;
    const char* unit;
    double slack; // smaller changes are noise, whatever the percentage. Negative: too uneven to compare with other builds
    int digits;
};
inline constexpr PerfMetric kPerfMetrics[] = {
    {"frame", "Frame time", "ms", 0.3, 2},   {"p99", "1% worst frames", "ms", 1.0, 2}, {"worst", "Worst frame", "ms", -1.0, 2},
    {"tick", "Tick time", "ms", 0.1, 3},     {"gpu", "GPU time", "ms", 0.3, 2},        {"memory", "Memory", "MB", 32.0, 0},
    {"gpumemory", "GPU memory", "MB", 32.0, 0}, {"load", "Load time", "ms", 300.0, 0}, {"allocations", "Allocations per frame", "", 1.0, 2},
    {"hitches", "Hitches", "", -1.0, 0}, // counted from the frame times (engine module game 0.2.94)
};
const PerfMetric* perfMetric(const std::string& key); // nullptr: there is none
std::string perfText(const PerfMetric& metric, double value); // "8.25 ms"

using PerfValues = std::vector<std::pair<std::string, double>>; // by PerfMetric::key
const double* perfValue(const PerfValues& values, const std::string& key);

struct PerfTest {
    std::string name, scene;
    double seconds = 10.0, warmup = 3.0;
    uint64_t seed = 1;
    uint32_t width = 1280, height = 720;
    int quality = -1;
    unsigned runs = 3; // the middle one of each value counts
    double slower = 20.0;
    PerfValues budgets;
    std::string settings() const; // all that changes the numbers, in one line
};
std::string perfFile(const Project& project);
std::vector<PerfTest> parsePerfTests(const std::string& text, std::vector<std::string>* problems = nullptr);
std::vector<PerfTest> readPerfTests(const Project& project, std::vector<std::string>* problems = nullptr);
// The text of performance.txt with another limit ("" takes the line out) for one run. Everything else stays as it is
std::string withBudget(const std::string& text, const std::string& run, const std::string& metric, const std::string& limit);
std::string withPerfRun(const std::string& text, const std::string& name); // with one more run, also into an empty file

std::vector<std::string> perfArgs(const std::string& game, const PerfTest& test, const std::string& report);
struct PerfRun {
    PerfValues values;
    std::string pc; // "Intel(R) Graphics, Core Ultra 5 125U"
};
bool parsePerfRun(const std::string& output, const std::string& report, PerfRun& out); // the BENCHMARK line, and benchmark.txt for the PC
PerfValues middleValues(const std::vector<PerfValues>& runs);

// The time of every frame of a run, in ms: the file the game writes beside its report, <report>.frames. Empty with an older engine
std::vector<float> parseFrames(const std::string& text);
// A frame that stands out of its run: over twice the usual frame (the median) and at least 8 ms over it
std::vector<size_t> hitches(const std::vector<float>& frames);

// What is wrong with these numbers. before: of the last builds on this PC, for what is usual
std::vector<std::string> perfProblems(const PerfTest& test, const PerfValues& now, const std::vector<PerfValues>& before);

} // namespace mkqa
