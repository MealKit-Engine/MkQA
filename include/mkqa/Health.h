#pragma once

// How the versions of the game do, from the reports: how often it crashed, in how many places, and which of those places no older version
// had. No window/ImGui.
#include "mkqa/Reports.h"

#include <string>
#include <vector>

namespace mkqa {

struct VersionHealth {
    std::string version;       // gameVersion of the reports, "" for those that don't say
    size_t crashes = 0;        // crash reports
    size_t bugs = 0, desyncs = 0;
    size_t matches = 0;        // replays kept (project setting keepReplays)
    size_t places = 0;         // different places it crashed in
    std::vector<size_t> added; // for each place no older version had (none for the oldest): the index of its newest report
};
// Newest version first, the one without a version last. reports: loaded and resolved
std::vector<VersionHealth> versionHealth(const std::vector<Report>& reports);
std::string healthText(const std::vector<VersionHealth>& versions, const std::vector<Report>& reports);

} // namespace mkqa
