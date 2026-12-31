#pragma once

// Finds the change that broke a test: binary search over the commits between one where it passed and one where it fails. Every step checks
// out that commit in a copy of the repository under build/mkqa (git worktree; the project's own files are never touched), builds it and runs
// the test as it is now. No window/ImGui.
#include "mkqa/History.h"

#include <functional>
#include <string>
#include <vector>

namespace mkqa {

enum class Verdict { Good, Bad, Skip }; // Skip: it can't be told at this commit (it doesn't build)

// commits: oldest first, the ones after the last good one, up to the bad one (the last). The index of the first bad one; when commits that
// can't be told lie right before it, first is the oldest of them (equal to last when there are none)
struct BisectRange {
    size_t first = 0, last = 0;
    bool stopped = false;
};
BisectRange bisect(size_t commits, const std::function<Verdict(size_t)>& test, const std::function<bool()>& stopped = {});

// The commit of the last build a test passed in ("" when the history has none): where a search starts
std::string lastPassedCommit(const std::vector<BuildRecord>& builds, const std::string& id);

struct BisectRequest {
    Project project;
    std::string test;       // TestItem::id
    std::string good, bad;  // commits; bad "" is HEAD, good "" is looked for further and further back
    bool engine = false;    // search the engine's commits instead of the game's (good and bad are commits of the engine repository)
    bool remembered = false; // good comes from the history, not from a person: when it doesn't pass after all, an older one is looked for
};
struct BisectResult {
    bool found = false;
    std::vector<std::string> commits; // one line per suspect: "<hash> <date> <author>: <subject>", oldest first; one line when it is certain
    std::string error;
};
// log: a line for every step
BisectResult findBreakingChange(const BisectRequest& request, const std::function<void(const std::string&)>& log, const std::function<bool()>& stopped = {});

} // namespace mkqa
