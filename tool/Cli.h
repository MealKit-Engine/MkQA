#pragma once

// MkQA without a window, for scripts and CI. The options are listed in main.cpp and in README.md
#include <cstdint>
#include <string>
#include <vector>

namespace mkqa::tool {

struct Cli {
    std::string project, file, junit, html, results;
    std::string show, issue, makeScenario;
    bool list = false, runTests = false, history = false;
    // Which tests
    std::vector<std::string> names, tags;
    std::string suite;
    bool mpTest = false;
    std::vector<uint32_t> clients, lag, jitter;
    std::vector<double> loss;
    unsigned random = 0, players = 1, ticks = 0;
    uint64_t seed = 1;
    std::string scene;
    // How
    unsigned timeout = 0, repeat = 1;
    int jobs = -1, retry = -1; // -1: as the project's settings say
    double soak = 0.0;
    bool failOnFlaky = false, noResults = false;

    bool take(int& i, int argc, char** argv);
    bool wanted() const { return list || runTests || history || !show.empty() || !issue.empty() || !makeScenario.empty(); }
    int run(); // the exit code
};

} // namespace mkqa::tool
