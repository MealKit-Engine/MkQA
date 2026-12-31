#pragma once

// Builds the game before it is tested, with the engine's own build script (engine tools/build.ps1 -Project <folder> -Config <config>), so
// a run never tests an old build. No window/ImGui.
#include "mkqa/Reports.h"

#include <functional>
#include <string>
#include <vector>

namespace mkqa {

// The engine folder that has tools/build.ps1: the project's engine line, the build root (a sample), MEALKIT_ROOT, or a MealKit folder beside
// the project or two levels up (the places the project's own build.ps1 looks). "" when there is none
std::string buildEngine(const Project& project);
// The command that builds folder (the project's build root, or a copy of it) in a configuration ("Release", "Sanitize"). Empty and error
// when the engine isn't found
std::vector<std::string> buildArgs(const Project& project, const std::string& folder, const std::string& config, std::string& error);

struct BuildOutcome {
    bool ok = false, stopped = false;
    std::string output; // or why it couldn't start
};
BuildOutcome buildGame(const Project& project, const std::string& folder, const std::string& config, const std::function<bool()>& stopRequested = {});
// The last lines of an output, for a short report of a failed build
std::string lastLines(const std::string& output, size_t lines);

} // namespace mkqa
