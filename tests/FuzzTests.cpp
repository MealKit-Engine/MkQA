// Broken recordings, report zips and test files, which come from other people's PCs: nothing may crash. Options in mkcontract/Fuzz.h
#include "mkqa/Reports.h"
#include "mkqa/Runner.h"
#include "mkqa/Scenarios.h"
#include "mkqa/Symbols.h"
#include "mkqa/Tests.h"

#include <mkcontract/Files.h>
#include <mkcontract/Fuzz.h>

#include <cstdio>
#include <cstdlib>
#include <string>

using namespace mkqa;

namespace {

void must(bool ok, const char* what) {
    if (ok) return;
    std::fprintf(stderr, "wrong: %s\n", what);
    std::abort();
}

void recording(std::string_view in) {
    const Recording r = readRecording({in.begin(), in.end()});
    if (r.valid) must(r.players >= 1 && r.players <= 8 && static_cast<uint64_t>(r.ticks) * r.players * 8 <= in.size(), "more ticks than bytes");
}

void zip(std::string_view in) {
    const std::string path = "fuzz_report.zip";
    must(mkcontract::writeFile(path, in), "cannot write the zip");
    Entry entry;
    std::string error;
    Report report;
    if (fileEntry(path, entry, error)) loadReport(entry, report);
}

void scenario(std::string_view in) {
    const ScenarioDoc doc = ScenarioDoc::parse(std::string(in));
    (void)doc.problems(), (void)doc.checks(), (void)doc.params();
    const std::string text = doc.text();
    must(ScenarioDoc::parse(text).text() == text, "a written scenario reads as another one");
    Project project;
    project.directory = "fuzz_project";
    writeFindings(project, "a.scenario", std::string(in));
}

// A zip with stored files
std::string zipOf(const std::vector<std::pair<std::string, std::string>>& files) {
    std::string out, directory;
    const auto put = [](std::string& to, uint32_t v, int bytes) { for (int i = 0; i < bytes; ++i) to += static_cast<char>(v >> (8 * i)); };
    for (const auto& [name, data] : files) {
        uint32_t crc = 0xFFFFFFFFu;
        for (const char c : data) {
            crc ^= static_cast<unsigned char>(c);
            for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
        const uint32_t at = static_cast<uint32_t>(out.size()), size = static_cast<uint32_t>(data.size());
        const auto common = [&](std::string& to) { put(to, 20, 2), put(to, 0, 2), put(to, 0, 2), put(to, 0, 4), put(to, ~crc, 4), put(to, size, 4), put(to, size, 4), put(to, static_cast<uint32_t>(name.size()), 2), put(to, 0, 2); };
        put(out, 0x04034B50, 4), common(out), out += name + data;
        put(directory, 0x02014B50, 4), put(directory, 20, 2), common(directory), put(directory, 0, 2), put(directory, 0, 2), put(directory, 0, 2), put(directory, 0, 4), put(directory, at, 4), directory += name;
    }
    const uint32_t start = static_cast<uint32_t>(out.size());
    out += directory;
    put(out, 0x06054B50, 4), put(out, 0, 4), put(out, static_cast<uint32_t>(files.size()), 2), put(out, static_cast<uint32_t>(files.size()), 2), put(out, static_cast<uint32_t>(directory.size()), 4), put(out, start, 4), put(out, 0, 2);
    return out;
}

} // namespace

std::vector<mkcontract::fuzz::Target> mkcontract::fuzz::targets() {
    const std::vector<uint8_t> played = randomRecording({5, 2, 20, ""});
    const std::string rec(played.begin(), played.end()), info = "# MealKit crash report\nengine = 0.9.75\nscene = scenes/a.scene\nnote = it fell\ntick = 12\nplayers = 2\n";
    const std::string crash = "reason = access violation\naddress = 0x7ff6\n#0 game.exe+0x1234 f a.cpp:12\n#1 ntdll.dll+0x22\n";
    return {{"recording", recording, {rec}},
            {"zip", zip, {zipOf({{"info.txt", info}, {"log.txt", "[info] a\n"}, {"replay.rec", rec}}), zipOf({{"2026-10-28_13-53/info.txt", info}, {"2026-10-28_13-53/crash.txt", crash}, {"2026-10-28_13-53/crash.dmp", "MDMP"}})}},
            {"dump", [](std::string_view in) { DumpSite site; readDumpSite({in.begin(), in.end()}, site); }, {std::string("MDMP\x93\xA7\0\0\2\0\0\0\x20\0\0\0", 16) + std::string(64, '\0')}},
            {"stack", [](std::string_view in) { parseStack(std::string(in)); }, {crash}},
            {"scenario", scenario, {"# a\n#@ tags smoke\nseed 7\nscene scenes/a.scene\ninputs a.rec\nticks 900\ntick 300 slots[0].falls == 1\ntick 10s phase != Results\n"}},
            {"output", [](std::string_view in) { scenarioResult(std::string(in), 6, 1.0, 0); mpTestResult(std::string(in), 1, 1.0, 0); },
             {"Build: version 0.1.0, commit abc\nSCENARIO FAIL a.scenario:3 tick 1 a == 1 (got 2)\nSCENARIO FAIL a.scenario failed=1/2\n"}},
            {"symbols", [](std::string_view in) { parseAddr2line(std::string(in), 3); parseAtos(std::string(in), 3); }, {"0x1\nf()\na.cpp:12\n0x2\n??\n??:0\n", "f (in game) (a.cpp:12)\n"}}};
}

MKCONTRACT_FUZZ_MAIN
