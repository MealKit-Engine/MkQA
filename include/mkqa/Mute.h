#pragma once

// Known failures that don't fail a run while somebody works on them: <project>/qa/muted.txt, which belongs into version control.
//   @format qa-muted 1
//   <test id> | <until: 2027-01-31, or always> | <why>
// A muted test still runs and shows what it found. After its date it counts again, so nothing stays hidden by accident. No window/ImGui.
#include "mkqa/Reports.h"

#include <string>
#include <vector>

namespace mkqa {

struct Muted {
    std::string test, until, why; // until "": always
    bool active(const std::string& today) const { return until.empty() || today.substr(0, 10) <= until; }
};
std::vector<Muted> readMuted(const Project& project);
const Muted* mutedTest(const std::vector<Muted>& muted, const std::string& test, const std::string& today); // nullptr: not muted today
bool muteTest(const Project& project, const Muted& entry, std::string& error); // over an entry of that test
bool unmuteTest(const Project& project, const std::string& test, std::string& error);
std::string dateAfter(const std::string& today, unsigned days); // "2026-12-31", 14 → "2027-01-14"

} // namespace mkqa
