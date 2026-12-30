#include "mkqa/Desync.h"

#include <mkcontract/Files.h>
#include <mkcontract/Text.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <map>
#include <unordered_map>

namespace mkqa {
namespace {

using Values = std::vector<std::pair<std::string, std::string>>;

std::string attributeName(const std::string& s) {
    if (s == "p") return "position";
    if (s == "q") return "rotation";
    if (s == "v") return "velocity";
    if (s == "w") return "spin";
    return s;
}

bool isId(const std::string& s) { return s.size() == 8 && s.find_first_not_of("0123456789abcdef") == std::string::npos; }
bool isNumber(const std::string& s) { // also "-nan(ind)" and "inf"
    const size_t at = !s.empty() && s[0] == '-' ? 1 : 0;
    return at < s.size() && (std::isdigit(static_cast<unsigned char>(s[at])) || s.compare(at, 3, "nan") == 0 || s.compare(at, 3, "inf") == 0);
}

// "body 3 00000003 p 1 2 3 q 0 0 0 1", "character 1 p 1 2 3 ground 0", "joint 2 <id> <id> target ..." (engine PhysicsWorld::writeState)
void addPhysics(const std::string& line, Values& out) {
    const std::vector<std::string> words = mkcontract::splitWords(line);
    if (words.size() < 2) return;
    const std::string thing = words[0] + " " + words[1] + " ";
    std::string name = "id", value;
    const auto put = [&] {
        if (!value.empty()) out.emplace_back(thing + name, value);
        value.clear();
    };
    bool ids = true;
    for (size_t i = 2; i < words.size(); ++i) {
        ids = ids && isId(words[i]);
        if (!ids && !isNumber(words[i])) {
            put();
            name = attributeName(words[i]);
            continue;
        }
        value += (value.empty() ? "" : " ") + words[i];
    }
    put();
}

std::vector<DesyncValue> differences(const std::vector<DesyncDump>& dumps, Values DesyncDump::* which) {
    std::vector<DesyncValue> all;
    std::unordered_map<std::string, size_t> at;
    for (size_t d = 0; d < dumps.size(); ++d)
        for (const auto& [path, value] : dumps[d].*which) {
            const auto [it, added] = at.emplace(path, all.size());
            if (added) all.push_back({path, std::vector<std::string>(dumps.size())});
            all[it->second].values[d] = value;
        }
    std::erase_if(all, [](const DesyncValue& v) { return std::all_of(v.values.begin(), v.values.end(), [&](const std::string& s) { return s == v.values[0]; }); });
    return all;
}

} // namespace

bool readDesyncDump(const std::string& path, DesyncDump& out, std::string& error) {
    out = {};
    out.file = path;
    std::string text;
    if (!mkcontract::readFile(path, text)) {
        error = "cannot open " + path;
        return false;
    }
    bool known = false;
    std::string section;
    for (const std::string& line : mkcontract::splitLines(text)) {
        mkcontract::FormatLine format;
        if (mkcontract::parseFormatLine(line, format) == mkcontract::FormatParse::Ok) {
            known = format.kind == "desync";
            continue;
        }
        if (line.empty() || line[0] == '#') continue;
        if (line[0] == '[' && line.back() == ']') {
            section = line.substr(1, line.size() - 2);
            continue;
        }
        if (section == "state") {
            const size_t eq = line.find(" = "); // an empty text ends in " =" once the line is trimmed
            if (eq != std::string::npos) out.state.emplace_back(line.substr(0, eq), line.substr(eq + 3));
            else if (line.ends_with(" =")) out.state.emplace_back(line.substr(0, line.size() - 2), "\"\"");
        } else if (section == "bodies") {
            addPhysics(line, out.physics);
        } else {
            const size_t space = line.find(' ');
            if (space == std::string::npos) continue;
            const std::string key = line.substr(0, space), value = mkcontract::trim(line.substr(space));
            if (section == "hashes") out.hashes.emplace_back(static_cast<uint32_t>(std::strtoul(key.c_str(), nullptr, 10)), value);
            else if (!section.empty()) continue; // of a newer engine
            else if (key == "player") out.player = static_cast<uint32_t>(std::strtoul(value.c_str(), nullptr, 10));
            else if (key == "tick") out.tick = static_cast<uint32_t>(std::strtoul(value.c_str(), nullptr, 10));
            else if (key == "seed") out.seed = std::strtoull(value.c_str(), nullptr, 16);
            else if (key == "content") out.content = value;
            else if (key == "note") out.note = value;
        }
    }
    if (!known) error = "not a desync dump";
    return known;
}

DesyncDiff compareDumps(const std::vector<DesyncDump>& dumps) {
    DesyncDiff out;
    for (const DesyncDump& d : dumps) {
        out.players.push_back(d.player);
        if (!d.note.empty()) out.notes.push_back("player " + std::to_string(d.player) + ": " + d.note);
    }
    if (dumps.size() < 2) return out;
    const auto unlike = [&](auto DesyncDump::* what) { return std::any_of(dumps.begin(), dumps.end(), [&](const DesyncDump& d) { return d.*what != dumps[0].*what; }); };
    if (unlike(&DesyncDump::seed)) out.notes.push_back("the dumps are of different matches");
    if (unlike(&DesyncDump::content)) out.notes.push_back("the players had different game data");
    if (unlike(&DesyncDump::tick)) out.notes.push_back("the dumps are of different ticks");

    // The first tick all of them know whose hashes aren't the same, and who is alone with theirs
    for (const auto& [tick, hash] : dumps[0].hashes) {
        std::map<std::string, std::vector<uint32_t>> groups;
        bool everywhere = true;
        for (const DesyncDump& d : dumps) {
            const auto it = std::find_if(d.hashes.begin(), d.hashes.end(), [t = tick](const auto& h) { return h.first == t; });
            if (it == d.hashes.end()) everywhere = false;
            else groups[it->second].push_back(d.player);
        }
        if (!everywhere) continue;
        ++out.commonTicks;
        if (groups.size() < 2) continue;
        out.tick = tick;
        size_t most = 0, times = 0;
        for (const auto& [h, players] : groups) {
            if (players.size() > most) most = players.size(), times = 0;
            times += players.size() == most;
        }
        if (times == 1)
            for (const auto& [h, players] : groups)
                if (players.size() < most) out.odd.insert(out.odd.end(), players.begin(), players.end());
        std::sort(out.odd.begin(), out.odd.end());
        break;
    }
    out.state = differences(dumps, &DesyncDump::state);
    out.physics = differences(dumps, &DesyncDump::physics);
    return out;
}

std::string firstField(const DesyncDiff& d) { return !d.state.empty() ? d.state[0].path : !d.physics.empty() ? d.physics[0].path : std::string(); }

std::string desyncText(const DesyncDiff& d, size_t most) {
    std::string out;
    if (d.tick >= 0) out += "first tick that differs: " + std::to_string(d.tick) + "\n";
    else if (d.players.size() > 1) out += "the hashes of the " + std::to_string(d.commonTicks) + " common tick(s) are the same\n";
    for (const std::string& n : d.notes) out += "note: " + n + "\n";
    if (!d.odd.empty()) {
        out += "differs from the others:";
        for (const uint32_t p : d.odd) out += " player " + std::to_string(p);
        out += "\n";
    }
    if (d.players.size() < 2) return out + "only the dump of player " + (d.players.empty() ? "?" : std::to_string(d.players[0])) + ": the others' show what differs\n";
    const auto list = [&](const char* title, const std::vector<DesyncValue>& values) {
        out += std::string(title) + ": " + std::to_string(values.size()) + "\n";
        for (size_t i = 0; i < values.size() && (!most || i < most); ++i) {
            out += "  " + values[i].path + ":";
            for (size_t p = 0; p < values[i].values.size(); ++p)
                out += std::string(p ? " | " : " ") + "player " + std::to_string(d.players[p]) + " " + (values[i].values[p].empty() ? "(none)" : values[i].values[p]);
            out += "\n";
        }
        if (most && values.size() > most) out += "  ... " + std::to_string(values.size() - most) + " more\n";
    };
    list("state values that differ", d.state);
    list("physics values that differ", d.physics);
    return out;
}

} // namespace mkqa
