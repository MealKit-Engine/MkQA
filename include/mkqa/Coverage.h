#pragma once

// Which lines of the game's own code the tests ran. The game is built with coverage counters (engine build.ps1 -Config Coverage, clang on
// Linux and macOS), every test run leaves a profile, and LLVM's llvm-profdata and llvm-cov turn them into numbers. No window/ImGui.
#include "mkqa/Reports.h"

#include <string>
#include <vector>

namespace mkqa {

struct FileCoverage {
    std::string file; // from the project folder
    uint32_t lines = 0, hit = 0;
    double percent() const { return lines ? 100.0 * hit / lines : 0.0; }
};
struct Coverage {
    std::vector<FileCoverage> files; // the least covered first
    uint32_t lines = 0, hit = 0;
    double percent() const { return lines ? 100.0 * hit / lines : 0.0; }
};
Coverage parseLcov(const std::string& lcov, const std::string& projectDirectory); // only the project's own files
std::string coverageText(const Coverage& coverage);

std::string coverageExe(const Project& project);    // the headless game of the Coverage build, "" when it isn't built
std::string coverageFolder(const Project& project); // <work folder>/coverage: raw/, summary.lcov, html/
// Before the runs: removes the last profiles and tells the runs started from here where to write theirs
bool startCoverage(const Project& project, std::string& error);
// After them: the numbers, summary.lcov and the HTML report
bool finishCoverage(const Project& project, const std::string& headless, Coverage& out, std::string& error);
bool readCoverage(const Project& project, Coverage& out); // of the last run

} // namespace mkqa
