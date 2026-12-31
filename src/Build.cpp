#include "mkqa/Build.h"

#include "mkqa/Tests.h"

#include <mkcontract/Files.h>

#include <mkkit/Jobs.h>

#include <cstdlib>

namespace mkqa {

std::string buildEngine(const Project& project) {
    const auto own = mkcontract::pathOf(project.directory);
    const char* root = std::getenv("MEALKIT_ROOT");
    for (const std::string& folder : {project.engine, buildRoot(project), std::string(root ? root : ""), mkcontract::utf8Of(own.parent_path() / "MealKit"),
                                      mkcontract::utf8Of(own.parent_path().parent_path() / "MealKit")}) {
        if (folder.empty()) continue;
        if (mkcontract::pathExists(mkcontract::utf8Of(mkcontract::pathOf(folder) / "tools" / "build.ps1"))) return folder;
    }
    return {};
}

std::vector<std::string> buildArgs(const Project& project, const std::string& folder, const std::string& config, std::string& error) {
    const std::string engine = buildEngine(project);
    if (engine.empty()) {
        error = "the engine's tools/build.ps1 isn't there: set the engine line in mealkit.project";
        return {};
    }
    const std::string script = mkcontract::utf8Of(mkcontract::pathOf(engine) / "tools" / "build.ps1");
#if defined(_WIN32)
    std::vector<std::string> args = {"powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File"};
#else
    std::vector<std::string> args = {"pwsh", "-NoProfile", "-File"};
#endif
    for (const std::string& a : {script, std::string("-Project"), folder, std::string("-Config"), config}) args.push_back(a);
    return args;
}

BuildOutcome buildGame(const Project& project, const std::string& folder, const std::string& config, const std::function<bool()>& stopRequested) {
    BuildOutcome out;
    const std::vector<std::string> args = buildArgs(project, folder, config, out.output);
    if (args.empty()) return out;
    mkkit::RunOptions options;
    options.stop = mkkit::StopMode::Kill;
    options.stopRequested = stopRequested;
    const mkkit::RunResult r = mkkit::runProgram(args, options);
    out.output = r.output, out.stopped = r.stopped, out.ok = r.exitCode == 0 && !r.stopped;
    return out;
}

std::string lastLines(const std::string& output, size_t lines) {
    size_t end = output.size();
    while (end > 0 && (output[end - 1] == '\n' || output[end - 1] == '\r')) --end;
    size_t at = end;
    for (size_t n = 0; at > 0; --at)
        if (output[at - 1] == '\n' && ++n >= lines) break;
    return output.substr(at, end - at);
}

} // namespace mkqa
