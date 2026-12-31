#include "mkqa/Schedule.h"

#include <cstdint>
#include <cstdio>

namespace mkqa {
namespace {

std::string shQuote(const std::string& s) {
    std::string out = "'";
    for (const char c : s) out += c == '\'' ? std::string("'\\''") : std::string(1, c);
    return out + "'";
}

// In a batch file: quoted, and % twice so it isn't taken as a variable
std::string cmdQuote(const std::string& s) {
    std::string out = "\"";
    for (const char c : s) {
        if (c == '%') out += "%%";
        else if (c != '"') out += c; // not in a file name, and nothing MkQA takes needs it
    }
    return out + "\"";
}

} // namespace

std::string scheduleName(const std::string& project) {
    std::string path = project;
    while (path.size() > 1 && (path.back() == '/' || path.back() == '\\')) path.pop_back();
    uint32_t hash = 2166136261u; // FNV-1a
    for (const char c : path) hash = (hash ^ static_cast<unsigned char>(c)) * 16777619u;
    std::string folder = path.substr(path.find_last_of("/\\") + 1);
    for (char& c : folder)
        if (std::string("\"'\\/:*?<>|%# ").find(c) != std::string::npos) c = '-';
    char hex[16];
    std::snprintf(hex, sizeof hex, "%08x", static_cast<unsigned>(hash));
    return "MkQA " + folder + " " + hex;
}

bool scheduleTime(const std::string& text, unsigned& hour, unsigned& minute) {
    const auto digit = [&](size_t i) { return text[i] >= '0' && text[i] <= '9'; };
    if (text.size() != 5 || text[2] != ':' || !digit(0) || !digit(1) || !digit(3) || !digit(4)) return false;
    hour = static_cast<unsigned>((text[0] - '0') * 10 + text[1] - '0');
    minute = static_cast<unsigned>((text[3] - '0') * 10 + text[4] - '0');
    return hour < 24 && minute < 60;
}

std::string scheduleScript(const std::vector<std::string>& command, bool windows) {
    std::string line;
    for (const std::string& a : command) line += (line.empty() ? "" : " ") + (windows ? cmdQuote(a) : shQuote(a));
    if (windows) return "@echo off\r\nchcp 65001 >nul\r\n" + line + "\r\n";
    return "#!/bin/sh\n" + line + "\n";
}

std::string crontabWith(const std::string& crontab, const std::string& name, const std::string& line) {
    const std::string mark = "# " + name;
    std::string out;
    for (size_t at = 0; at < crontab.size();) {
        size_t end = crontab.find('\n', at);
        if (end == std::string::npos) end = crontab.size();
        const std::string old = crontab.substr(at, end - at);
        at = end + 1;
        if (old.size() >= mark.size() && old.compare(old.size() - mark.size(), mark.size(), mark) == 0) continue;
        out += old + "\n";
    }
    if (!line.empty()) out += line + "\n";
    return out;
}

std::string cronLine(const std::string& name, unsigned hour, unsigned minute, const std::string& script) {
    std::string command = "/bin/sh " + shQuote(script), escaped;
    for (const char c : command) escaped += c == '%' ? std::string("\\%") : std::string(1, c); // cron reads % as a line end
    return std::to_string(minute) + " " + std::to_string(hour) + " * * * " + escaped + " # " + name;
}

} // namespace mkqa
