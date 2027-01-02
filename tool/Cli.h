#pragma once

// MkQA without a window, for scripts and CI. The options are listed in main.cpp and in README.md
#include <mkcontract/Write.h>

#include <cstdint>
#include <string>
#include <vector>

namespace mkqa::tool {

struct Cli {
    std::string project, file, junit, html, results;
    std::string show, issue, makeScenario, open;
    std::string files; // with show: the folder its screenshot, log and recording go to
    bool fields = false;
    std::string tick; // with fields and open: "300", "2.5s"
    mkcontract::WriteJob write; // of tests/*.scenario
    bool check = false, checkAll = false; // every file of the project; checkAll: also print the good ones
    std::vector<std::string> toolPaths;   // with check: folders with tools, before the installed ones
    bool list = false, runTests = false, history = false;
    bool performance = false, pictures = false, saves = false, screens = false; // with runTests: these too
    std::vector<std::string> approve, accept;    // names of picture and performance tests, or "all"
    // Which tests
    std::vector<std::string> names, tags;
    std::string suite;
    bool mpTest = false;
    std::vector<uint32_t> clients, lag, jitter;
    std::vector<double> loss;
    unsigned random = 0, players = 1, ticks = 0;
    uint64_t seed = 1;
    bool seedGiven = false;
    std::string scene;
    // How
    unsigned timeout = 0, repeat = 1;
    int jobs = -1, retry = -1; // -1: as the project's settings say
    double soak = 0.0;
    bool failOnFlaky = false, noResults = false;
    bool coverage = false;   // with runTests: the build that counts which lines of the game ran
    bool memoryCheck = false; // with runTests: the memory-checked build; its results aren't kept (times and history are the Release build's)

    bool build = false;          // with runTests: build the game first
    std::string bisect, good, bad; // the test whose breaking change is looked for, between two commits
    bool engineCommits = false;  // with bisect: the engine's commits, not the game's
    bool health = false;         // reports and crash places by game version
    std::string shard;           // "2/4": this machine runs the second quarter of the tests
    std::string notify;          // a webhook that is told when the run fails (else MKQA_NOTIFY)
    std::string mute, unmute, until, why; // qa/muted.txt
    // --balance <matches>: bot matches, and what they say about the game's balance
    unsigned balance = 0;
    bool playersGiven = false;
    std::string length, tuning; // of a match ("180", "3m"); a second tuning file to compare with
    // Every day at that time, "03:00": the other options say what runs. unschedule: not anymore
    std::string schedule;
    bool unschedule = false;
    std::string userDir;           // where the scheduled script goes
    std::vector<std::string> kept; // the arguments taken, without the two above

    bool take(int& i, int argc, char** argv);
    bool takeOne(int& i, int argc, char** argv);
    bool wanted() const { return !schedule.empty() || unschedule || check || list || runTests || history || !show.empty() || !issue.empty() || !makeScenario.empty() || !open.empty() || fields || health || !bisect.empty() || balance || !mute.empty() || !unmute.empty() || !approve.empty() || !accept.empty() || write.asked(); }
    int run(); // the exit code
};

} // namespace mkqa::tool
