#pragma once

// Balance runs: the game's headless build plays many bot matches, several at once, and this adds up what it printed: how long
// rounds take and who wins them, the win rate of each choice players start with, how often each kind of event happens (and which
// never do), and the numbers of the state at the end. No window/ImGui. A game reports all but the rounds and choices without
// any code of its own (module game 0.2.120).
#include "mkqa/Tests.h"

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace mkqa {

struct BalanceSettings {
    unsigned matches = 200, players = 2;
    double seconds = 180.0; // of one match
    uint64_t seed = 1;      // of the first; the others count up
    std::string scene;      // "": the project's start scene
    std::string tuning;     // a second tuning file, played over the same seeds; "": no comparison
    unsigned jobs = 0;      // matches at once; 0: one a core, at most 16
    unsigned timeoutSeconds = 600;
};

// What one match printed
struct BalanceMatch {
    struct Round {
        uint32_t ticks = 0;
        int winner = -1;      // side, -1: nobody
        uint32_t winners = 0; // the player slots that won
    };
    struct Pick {
        uint32_t player = 0;
        std::string choice; // "body 2"
    };
    std::vector<Round> rounds;
    std::vector<Pick> picks;
    std::vector<std::pair<std::string, uint64_t>> events; // kind, times
    std::map<std::string, double> values;                  // the state's numbers, those of a list added up
    std::string hash;                                      // of the state at the end
};
BalanceMatch parseBalanceMatch(const std::string& output);

// All matches of one tuning
struct BalanceTotals {
    struct Range {
        double sum = 0.0, low = 0.0, high = 0.0;
    };
    struct Choice {
        uint64_t rounds = 0, won = 0; // rounds played with it (one per player who had it), and won
        uint64_t picked = 0;          // players who started with it, over all matches
    };
    struct Event {
        uint64_t times = 0, matches = 0; // how often, and in how many matches at all
    };
    uint32_t matches = 0;
    uint64_t rounds = 0, unwon = 0;
    double ticks = 0.0;
    uint32_t shortest = 0, longest = 0;
    std::map<uint32_t, uint64_t> wins; // side → rounds
    std::map<std::string, Choice> choices;
    std::map<std::string, Event> events;
    std::map<std::string, Range> values;
    std::set<std::string> outcomes; // the different end states
    void add(const BalanceMatch& match);
};

struct BalanceResult {
    BalanceTotals totals[2]; // [1]: the compared tuning
    uint32_t failed = 0;
    std::string error; // the output of the first match that failed (its end)
    bool stopped = false;
};
// The command line of one match
std::vector<std::string> balanceArgs(const Project& project, const std::string& headless, const BalanceSettings& settings, uint64_t seed, bool compared);
BalanceResult runBalance(const Project& project, const std::string& headless, const BalanceSettings& settings, const std::function<bool()>& stopRequested,
                         const std::function<void(size_t done, size_t of)>& progress = {});

// What is worth a look first: choices or sides that win far more often than others, events that never happen, matches that
// were all the same
std::vector<std::string> balanceNotes(const BalanceSettings& settings, const BalanceResult& result);
// What bots can't tell, said under every report
extern const char* const kBalanceLimits;
std::string balanceText(const Project& project, const BalanceSettings& settings, const BalanceResult& result);
std::string balanceHtml(const std::string& game, const Project& project, const BalanceSettings& settings, const BalanceResult& result);

} // namespace mkqa
