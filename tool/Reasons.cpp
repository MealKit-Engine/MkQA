// The reasons the library gives for what it couldn't do are English, which the command line and the written reports keep. The window says
// them in its language: each one has a template here, and its line in strings/.
#include "Reasons.h"

#include "Strings.h"

#include <vector>

namespace mkqa {
namespace {

// "%s": a part that is only known when it happens (a file, a number, another reason); "%%": a percent sign
const char* const kReasons[] = {
    trn("qa/performance.txt has no run %s"),
    trn("tests/golden/shots.txt has no shot %s"),
    trn("cannot write %s"),
    trn("cannot write to %s"),
    trn("cannot read %s"),
    trn("cannot open %s"),
    trn("pictures of the game need engine 0.9.75 or newer (this project has %s)"),
    trn("cannot read the recording %s"),
    trn("cannot read the recording"),
    trn("the recording has only %s ticks"),
    trn("the recording ends at tick %s"),
    trn("the recording is on another drive than %s"),
    trn("no .save files in %s"),
    trn("performance, picture, save and screen tests don't run with memory checks or coverage"),
    trn("the game isn't built for coverage (build.ps1 -Config Coverage)"),
    trn("the game isn't built with memory checks (build.ps1 -Config Sanitize)"),
    trn("cannot copy the saves to %s"),
    trn("the game was built with an engine before 0.9.75, which can't draw the same frames twice: build it with a newer one"),
    trn("no picture was drawn"),
    trn("no approved picture yet: look at this one and approve it"),
    trn("the game was built with an engine that can't check saves yet: build it with a newer one"),
    trn("the game didn't run"),
    trn("the game never loaded %s"),
    trn("the game ended without a benchmark"),
    trn("MkUI didn't finish the check"),
    trn("the screen check failed"),
    trn("(exit code %s)"),
    trn("no end after %s s: stopped"),
    trn("FAIL: no end after %s s: stopped"),
    trn("FAIL: no result line (exit code %s)"),
    trn("memory check: %s"),
    trn("not the same twice: run %s differs from run 1 from tick %s on, with the same input"),
    trn("no SCENARIO line (exit code %s)"),
    trn("the checks passed, but the game ended with exit code %s"),
    trn("random [%s]: %s"),
    trn("the picture is %sx%s, the approved one %sx%s"),
    trn("%s of the picture is different (at most %s), in %sx%s pixels at %s, %s"),
    trn("not a readable PNG: %s"),
    trn("run %s first: there is no picture of it"),
    trn("%s: the game doesn't say it, so its budget can't be checked"),
    trn("%s is over the budget of %s"),
    trn("%s, usually %s"),
    trn("%s, usually %s (%s%% more)"),
    trn("there are no numbers of %s yet: run it first"),
    trn("\"%s\": %s"),
    trn("line %s: %s"),
    trn("it needs a name"),
    trn("there is one of that name"),
    trn("cannot read \"%s\""),
    trn("unknown word"),
    trn("it is budget [<run>] <value> <limit>"),
    trn("it is slower [<run>] <percent>"),
    trn("there is no value %s"),
    trn("%s is not a number"),
    trn("%s is a number"),
    trn("it is tolerance [<shot>] <difference> <percent>"),
    trn("it is ignore <shot> <x> <y> <width> <height>"),
    trn("it is <name> <scene> x y z yaw pitch, or game <name> tick <N>"),
    trn("it needs a tick or a frame"),
    trn("the name becomes a file's"),
    trn("there is no shot %s"),
    trn("the time is a tick (300) or seconds (2.5s)"),
    trn("no field"),
    trn("unknown comparison"),
    trn("no value"),
    trn("MkQA reads \"#@ tags <tag> ...\" and \"#@ param seed|scene|inputs|ticks <value> ...\""),
    trn("unknown key %s"),
    trn("not a MealKit input recording"),
    trn("unsupported recording version %s"),
    trn("bad player count"),
    trn("truncated loadouts"),
    trn("no such file"),
    trn("not a recording (.rec), a report (.zip) or a desync dump (desync_....txt)"),
    trn("not a zip file"),
    trn("broken zip directory"),
    trn("broken entry %s"),
    trn("encrypted entry %s"),
    trn("entry %s is compressed in a way that isn't read (method %s)"),
    trn("the report has no crash.dmp"),
    trn("the report has no input recording"),
    trn("tests/%s.scenario already exists"),
    trn("it exists already"),
    trn("not a desync dump"),
    trn("player %s: %s"),
    trn("the dumps are of different matches"),
    trn("the players had different game data"),
    trn("the dumps are of different ticks"),
    trn("no home folder"),
    trn("cannot use the trash %s: %s"),
    trn("cannot write to the trash %s"),
    trn("cancelled"),
    trn("the recycle bin refused it (%s)"),
    trn("no shared folder"),
    trn("cannot reach %s"),
    trn("the engine's tools/build.ps1 isn't there: set the engine line in mealkit.project"),
};

// The text between the "%s" of a template
std::vector<std::string> pieces(std::string_view s) {
    std::vector<std::string> out(1);
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 1 < s.size() && s[i + 1] == 's') out.emplace_back(), ++i;
        else if (s[i] == '%' && i + 1 < s.size() && s[i + 1] == '%') out.back() += '%', ++i;
        else out.back() += s[i];
    }
    return out;
}

// Whether the line is this template, and what stands at each "%s"
bool matches(std::string_view line, const std::vector<std::string>& parts, std::vector<std::string_view>& values) {
    values.clear();
    if (parts.size() == 1) return line == parts.front();
    if (!line.starts_with(parts.front())) return false;
    size_t at = parts.front().size();
    for (size_t i = 1; i + 1 < parts.size(); ++i) {
        const size_t next = line.find(parts[i], at + 1);
        if (next == std::string_view::npos) return false;
        values.push_back(line.substr(at, next - at));
        at = next + parts[i].size();
    }
    if (line.size() <= at + parts.back().size() || !line.ends_with(parts.back())) return false;
    values.push_back(line.substr(at, line.size() - parts.back().size() - at));
    return true;
}

std::string saidLine(std::string_view line) {
    // The template with the most text of its own: "cannot write to the trash %s", not "cannot write %s"
    const char* best = nullptr;
    size_t length = 0;
    std::vector<std::string_view> values, found;
    for (const char* reason : kReasons) {
        const std::vector<std::string> parts = pieces(reason);
        size_t own = 0;
        for (const std::string& p : parts) own += p.size();
        if (own > length && matches(line, parts, values)) best = reason, length = own, found = values;
    }
    if (best) {
        const std::vector<std::string> parts = pieces(tr(best));
        std::string out = parts.front();
        for (size_t i = 1; i < parts.size(); ++i) out += (i - 1 < found.size() ? saidLine(found[i - 1]) : std::string()) + parts[i];
        return out;
    }
    // A program's own words with its exit code behind them (Runner.cpp programProblem)
    if (const size_t code = line.rfind(" (exit code "); code != std::string_view::npos && line.ends_with(")")) {
        const std::string number(line.substr(code + 12, line.size() - code - 13));
        return saidLine(line.substr(0, code)) + " " + trf("(exit code %s)", number.c_str());
    }
    return std::string(line); // from the game or the system: as it is
}

} // namespace

std::string said(std::string_view english) {
    std::string out;
    for (size_t from = 0;;) {
        const size_t end = english.find('\n', from);
        out += saidLine(english.substr(from, end == std::string_view::npos ? end : end - from));
        if (end == std::string_view::npos) return out;
        out += '\n';
        from = end + 1;
    }
}

} // namespace mkqa
