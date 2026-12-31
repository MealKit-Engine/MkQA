#include "mkqa/Mute.h"

#include "mkqa/Triage.h"

#include <mkcontract/Files.h>
#include <mkcontract/Text.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <system_error>

namespace mkqa {
namespace {

std::string mutedFile(const Project& project) { return mkcontract::joinPath(qaFolder(project), "muted.txt"); }

// The test a line is about, "" for comments and the @format line
std::string lineTest(const std::string& line) {
    const std::string t = mkcontract::trim(line);
    if (t.empty() || t[0] == '#' || t[0] == '@') return {};
    return mkcontract::trim(t.substr(0, t.find('|')));
}

// The file without that test's line, and with line at the end when there is one
bool rewrite(const Project& project, const std::string& test, const std::string& line, std::string& error) {
    const std::string path = mutedFile(project);
    std::string text;
    if (!mkcontract::readFile(path, text) && mkcontract::pathExists(path)) {
        error = "cannot read " + path;
        return false;
    }
    std::string out;
    if (text.empty()) out = "@format qa-muted 1\n# known failures that don't fail a run: <test> | <until, or always> | <why>\n";
    for (const std::string& old : mkcontract::splitLines(text))
        if (lineTest(old) != test) out += old + "\n";
    if (!line.empty()) out += line + "\n";
    std::error_code ec;
    std::filesystem::create_directories(mkcontract::pathOf(qaFolder(project)), ec);
    if (mkcontract::writeFile(path, out)) return true;
    error = "cannot write " + path;
    return false;
}

bool isDate(const std::string& s) {
    if (s.size() != 10 || s[4] != '-' || s[7] != '-') return false;
    for (const size_t i : {0, 1, 2, 3, 5, 6, 8, 9})
        if (s[i] < '0' || s[i] > '9') return false;
    return true;
}

} // namespace

std::vector<Muted> readMuted(const Project& project) {
    std::vector<Muted> out;
    std::string text;
    if (!mkcontract::readFile(mutedFile(project), text)) return out;
    for (const std::string& line : mkcontract::splitLines(text)) {
        Muted m;
        m.test = lineTest(line);
        if (m.test.empty()) continue;
        const size_t first = line.find('|');
        if (first != std::string::npos) {
            const size_t second = line.find('|', first + 1);
            m.until = mkcontract::trim(line.substr(first + 1, second == std::string::npos ? std::string::npos : second - first - 1));
            if (second != std::string::npos) m.why = mkcontract::trim(line.substr(second + 1));
        }
        if (m.until == "always") m.until.clear();
        else if (!m.until.empty() && !isDate(m.until)) continue; // a typing mistake must not mute for good
        out.push_back(std::move(m));
    }
    return out;
}

const Muted* mutedTest(const std::vector<Muted>& muted, const std::string& test, const std::string& today) {
    for (const Muted& m : muted)
        if (m.test == test && m.active(today)) return &m;
    return nullptr;
}

bool muteTest(const Project& project, const Muted& entry, std::string& error) {
    std::string why = entry.why;
    std::replace(why.begin(), why.end(), '\n', ' ');
    return rewrite(project, entry.test, entry.test + " | " + (entry.until.empty() ? "always" : entry.until) + " | " + why, error);
}

bool unmuteTest(const Project& project, const std::string& test, std::string& error) { return rewrite(project, test, {}, error); }

std::string dateAfter(const std::string& today, unsigned days) {
    int y = 0;
    unsigned m = 0, d = 0;
    if (std::sscanf(today.c_str(), "%d-%u-%u", &y, &m, &d) != 3) return {};
    const std::chrono::sys_days start{std::chrono::year{y} / std::chrono::month{m} / std::chrono::day{d}};
    const std::chrono::year_month_day end{start + std::chrono::days{days}};
    char s[24];
    std::snprintf(s, sizeof s, "%04d-%02u-%02u", static_cast<int>(end.year()), static_cast<unsigned>(end.month()), static_cast<unsigned>(end.day()));
    return s;
}

} // namespace mkqa
