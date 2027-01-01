#include "mkqa/History.h"

#include "mkqa/Symbols.h"

#include <mkcontract/Files.h>
#include <mkcontract/Text.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <set>
#include <system_error>

namespace fs = std::filesystem;

namespace mkqa {
namespace {

std::string oneLine(std::string s) {
    s = s.substr(0, s.find('\n'));
    for (char& c : s)
        if (static_cast<unsigned char>(c) < 32) c = ' ';
    return s;
}

std::string number(double v, const char* format = "%.2f") {
    char s[32];
    std::snprintf(s, sizeof(s), format, v);
    return s;
}

// "Build: version 0.1.0, commit c6ea04d, simulation 73c9, clang-x64" → the word after a name
std::string part(const std::string& line, const char* name) {
    const size_t at = line.find(name);
    if (at == std::string::npos) return {};
    const size_t from = at + std::char_traits<char>::length(name);
    return mkcontract::trim(line.substr(from, line.find(',', from) - from));
}

// "count ms usual frame at name" of each, with | between: the name last, it may have spaces
std::string blamedText(const std::vector<HitchSystem>& all) {
    std::string out;
    for (const HitchSystem& s : all) {
        std::string name = s.name;
        for (char& c : name)
            if (c == '|' || c == '\t' || c == '\n' || c == '\r') c = ' ';
        out += (out.empty() ? "" : "|") + std::to_string(s.count) + " " + number(s.ms, "%.3f") + " " + number(s.usual, "%.3f") + " " + number(s.frame, "%.3f") + " " + number(s.at, "%.2f") + " " + name;
    }
    return out;
}

std::vector<HitchSystem> parseBlamed(const std::string& text) {
    std::vector<HitchSystem> out;
    for (size_t from = 0; from < text.size();) {
        const size_t end = std::min(text.find('|', from), text.size());
        const std::string one = text.substr(from, end - from);
        from = end + 1;
        HitchSystem s;
        int used = 0;
        if (std::sscanf(one.c_str(), "%u %f %f %f %f%n", &s.count, &s.ms, &s.usual, &s.frame, &s.at, &used) != 5) continue;
        if (static_cast<size_t>(used) + 1 < one.size()) s.name = one.substr(static_cast<size_t>(used) + 1);
        out.push_back(std::move(s));
    }
    return out;
}

std::string word(std::string s) { // one word in the file, "-" for none
    for (char& c : s)
        if (c == ' ' || c == '\t') c = '_';
    return s.empty() ? "-" : s;
}
std::string plain(const std::string& s) { return s == "-" ? std::string() : s; }

std::string safeName(std::string s) {
    for (char& c : s)
        if (std::string("<>:\"/\\|?* ").find(c) != std::string::npos || static_cast<unsigned char>(c) < 32) c = '-';
    return s;
}

bool failed(const TestRecord& t) { return t.state == TestState::Failed; }

bool readBuild(const std::string& path, BuildRecord& out) {
    std::string text;
    if (!mkcontract::readFile(path, text)) return false;
    out = {};
    out.file = path;
    bool known = false;
    for (const std::string& line : mkcontract::splitLines(text)) {
        mkcontract::FormatLine format;
        if (mkcontract::parseFormatLine(line, format) == mkcontract::FormatParse::Ok) {
            known = format.kind == "qa-results";
            continue;
        }
        std::string key, value;
        if (!mkcontract::splitKeyValue(line, key, value)) continue;
        const std::vector<std::string> words = mkcontract::splitWords(value);
        if (key == "build" && words.size() >= 3) out.version = plain(words[0]), out.commit = plain(words[1]), out.id = plain(words[2]);
        else if (key == "system") out.system = value;
        else if (key == "first") out.first = value;
        else if (key == "last") out.last = value;
        else if (key == "test") {
            const size_t tab = value.find('\t'), second = value.find('\t', tab == std::string::npos ? tab : tab + 1);
            if (tab == std::string::npos || words.size() < 4) continue;
            TestRecord t;
            for (const TestState s : {TestState::Flaky, TestState::Failed})
                if (words[0] == testStateName(s)) t.state = s;
            t.seconds = std::strtod(words[1].c_str(), nullptr);
            t.runs = static_cast<unsigned>(std::strtoul(words[2].c_str(), nullptr, 10));
            t.failedRuns = static_cast<unsigned>(std::strtoul(words[3].c_str(), nullptr, 10));
            size_t at = 0; // the date has a space in it: what is left before the tab
            for (int i = 0; i < 4 && at < tab; ++i) at = std::min(value.find(' ', at), tab - 1) + 1;
            t.date = value.substr(at, tab - at);
            t.id = value.substr(tab + 1, second == std::string::npos ? second : second - tab - 1);
            if (second != std::string::npos) t.message = value.substr(second + 1);
            out.tests.push_back(std::move(t));
        } else if (key == "perf") {
            std::vector<std::string> parts;
            for (size_t from = 0; from <= value.size();) {
                const size_t end = std::min(value.find('\t', from), value.size());
                parts.push_back(value.substr(from, end - from));
                from = end + 1;
            }
            if (parts.size() < 5) continue;
            PerfRecord p;
            const size_t space = parts[0].find(' ');
            const std::string state = parts[0].substr(0, space);
            p.failed = state == "failed", p.accepted = state == "accepted";
            if (space != std::string::npos) p.date = parts[0].substr(space + 1);
            p.id = parts[1], p.pc = parts[2], p.settings = parts[3];
            for (const std::string& w : mkcontract::splitWords(parts[4]))
                if (const size_t eq = w.find('='); eq != std::string::npos) p.values.emplace_back(w.substr(0, eq), std::strtod(w.c_str() + eq + 1, nullptr));
            if (parts.size() > 5) p.blamed = parseBlamed(parts[5]);
            out.perf.push_back(std::move(p));
        }
    }
    return known;
}

bool writeBuild(const std::string& path, BuildRecord& b, std::string& error) {
    std::sort(b.tests.begin(), b.tests.end(), [](const TestRecord& x, const TestRecord& y) { return x.id < y.id; });
    std::sort(b.perf.begin(), b.perf.end(), [](const PerfRecord& x, const PerfRecord& y) { return x.id != y.id ? x.id < y.id : x.pc < y.pc; });
    std::string text = "# Test results of one build (MkQA)\n@format qa-results 1\nbuild " + word(b.version) + " " + word(b.commit) + " " + word(b.id) + "\n";
    if (!b.system.empty()) text += "system " + b.system + "\n";
    text += "first " + b.first + "\nlast " + b.last + "\n";
    for (const TestRecord& t : b.tests)
        text += std::string("test ") + testStateName(t.state) + " " + number(t.seconds) + " " + std::to_string(t.runs) + " " + std::to_string(t.failedRuns) + " " + t.date + "\t" + t.id +
                (t.message.empty() ? "" : "\t" + t.message) + "\n";
    for (const PerfRecord& p : b.perf) {
        text += std::string("perf ") + (p.accepted ? "accepted" : p.failed ? "failed" : "ok") + " " + p.date + "\t" + p.id + "\t" + p.pc + "\t" + p.settings + "\t";
        for (size_t i = 0; i < p.values.size(); ++i) text += (i ? " " : "") + p.values[i].first + "=" + number(p.values[i].second, "%.6g");
        if (!p.blamed.empty()) text += "\t" + blamedText(p.blamed);
        text += "\n";
    }
    if (mkcontract::writeFile(path, text)) return true;
    error = "cannot write " + path;
    return false;
}

// Random input has other seeds every time: all of it is one test
constexpr const char* kRandomInput = "random input";
std::vector<TestResult> together(const std::vector<TestResult>& results) {
    std::vector<TestResult> out;
    TestResult random;
    random.id = kRandomInput;
    random.state = TestState::Passed;
    for (const TestResult& r : results) {
        if (!r.ended()) continue;
        if (r.id.rfind("random [", 0) != 0) {
            out.push_back(r);
            continue;
        }
        const bool bad = r.state == TestState::Failed;
        random.seconds = (random.seconds * random.runs + r.seconds) / (random.runs + 1);
        ++random.runs, random.failedRuns += bad;
        if (bad && random.state != TestState::Failed) random.state = TestState::Failed, random.failures = {r.id + ": " + (r.failures.empty() ? "" : r.failures[0])};
    }
    if (random.runs) out.push_back(std::move(random));
    return out;
}

std::string html(const std::string& s) {
    std::string out;
    for (const char c : s) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '"') out += "&quot;";
        else out += c;
    }
    return out;
}

} // namespace

std::string BuildRecord::label() const {
    std::string out = version;
    if (!commit.empty()) out += (out.empty() ? "" : " ") + commit;
    if (!id.empty()) out += (out.empty() ? "" : " ") + id.substr(0, 8);
    return out.empty() ? "?" : out;
}

const TestRecord* BuildRecord::find(const std::string& test) const {
    const auto it = std::find_if(tests.begin(), tests.end(), [&](const TestRecord& t) { return t.id == test; });
    return it == tests.end() ? nullptr : &*it;
}

BuildRecord buildOf(const std::string& line, const std::string& headless) {
    BuildRecord b;
    b.version = part(line, "version ");
    b.commit = part(line, "commit ");
    const size_t last = line.rfind(',');
    if (last != std::string::npos && line.find("simulation ") < last) b.system = mkcontract::trim(line.substr(last + 1));
    // Code that changed since the commit makes another build of the same commit. A game without a build id: its simulation at least
    b.id = fileBuildId(headless).substr(0, 12);
    if (b.id.empty()) b.id = part(line, "simulation ").substr(0, 12);
    return b;
}

std::string resultsFolder(const Project& project, const QaSettings& settings) {
    return settings.results.empty() ? mkcontract::joinPath(gameFolder(project.name), "qa-results") : settings.results;
}

bool keepResults(const std::string& folder, const BuildRecord& build, const std::vector<TestResult>& results, size_t keep, std::string& error) {
    if (std::none_of(results.begin(), results.end(), [](const TestResult& r) { return r.ended(); })) return true;
    const std::string path = mkcontract::joinPath(folder, safeName(word(build.version) + "_" + word(build.commit) + "_" + word(build.id) + "_" + word(build.system)) + ".txt");
    BuildRecord b;
    if (!readBuild(path, b)) b = build;
    const std::string date = nowText();
    if (b.first.empty()) b.first = date;
    b.last = date;
    for (const TestResult& r : together(results)) {
        auto it = std::find_if(b.tests.begin(), b.tests.end(), [&](const TestRecord& t) { return t.id == r.id; });
        if (it == b.tests.end()) it = b.tests.insert(it, TestRecord{});
        const bool failedBefore = r.id == kRandomInput && it->failedRuns > 0; // other seeds that pass don't take that back
        it->id = oneLine(r.id);
        if (failedBefore && r.state != TestState::Failed) {
            it->runs += r.runs;
            continue;
        }
        it->state = r.state;
        it->seconds = r.seconds;
        it->runs += r.runs, it->failedRuns += r.failedRuns;
        it->date = date;
        it->message = r.failures.empty() ? std::string() : oneLine(r.failures[0]);
        if (const std::string place = r.file + ":"; !r.file.empty() && it->message.rfind(place, 0) == 0) it->message = "line " + it->message.substr(place.size()); // the folder is that of one PC
    }
    for (const TestResult& r : results) {
        if (!r.ended() || r.perf.values.empty()) continue;
        auto it = std::find_if(b.perf.begin(), b.perf.end(), [&](const PerfRecord& p) { return p.id == r.id && p.pc == r.perf.pc; });
        if (it == b.perf.end()) it = b.perf.insert(it, PerfRecord{});
        const bool accepted = it->accepted && it->settings == r.perfSettings && r.state != TestState::Failed;
        *it = {oneLine(r.id), r.perf.pc, r.perfSettings, date, r.perf.values, r.state == TestState::Failed, accepted, r.perf.blamed};
    }
    if (!writeBuild(path, b, error)) return false;
    if (keep == 0) return true;
    std::vector<BuildRecord> all = readResults(folder);
    for (size_t i = 0; i + keep < all.size(); ++i) {
        std::error_code ec;
        fs::remove(mkcontract::pathOf(all[i].file), ec);
    }
    return true;
}

std::vector<BuildRecord> readResults(const std::string& folder) {
    std::vector<BuildRecord> out;
    std::error_code ec;
    for (fs::directory_iterator it(mkcontract::pathOf(folder), ec), end; !ec && it != end; it.increment(ec)) {
        BuildRecord b;
        if (it->path().extension() == ".txt" && readBuild(mkcontract::utf8Of(it->path()), b)) out.push_back(std::move(b));
    }
    std::sort(out.begin(), out.end(), [](const BuildRecord& a, const BuildRecord& b) {
        if (a.first != b.first) return a.first < b.first;
        if (const int v = compareVersions(a.version, b.version); v != 0) return v < 0;
        return a.last != b.last ? a.last < b.last : a.file < b.file;
    });
    return out;
}

std::vector<PerfValues> perfBefore(const std::vector<BuildRecord>& builds, const std::string& now, const std::string& id, const std::string& pc, const std::string& settings) {
    std::vector<PerfValues> out;
    for (size_t i = builds.size(); i-- > 0 && out.size() < 5;)
        for (const PerfRecord& p : builds[i].perf) {
            if (p.id != id || p.pc != pc || p.settings != settings || p.failed || (builds[i].id == now && !p.accepted)) continue;
            out.push_back(p.values);
            if (p.accepted) return out;
        }
    return out;
}

bool acceptPerf(const std::string& folder, const std::string& id, std::string& error) {
    // The numbers measured last, on whatever PC and build that was
    std::vector<BuildRecord> builds = readResults(folder);
    BuildRecord* build = nullptr;
    PerfRecord* last = nullptr;
    for (BuildRecord& b : builds)
        for (PerfRecord& p : b.perf)
            if (p.id == id && (!last || p.date >= last->date)) build = &b, last = &p;
    if (!last) {
        error = "there are no numbers of " + id + " yet: run it first";
        return false;
    }
    last->accepted = true, last->failed = false;
    for (TestRecord& t : build->tests)
        if (t.id == id && t.message.find(", usually ") != std::string::npos) t.state = TestState::Passed, t.message.clear();
    return writeBuild(build->file, *build, error);
}

const char* changeName(TestChange::Kind kind) {
    switch (kind) {
    case TestChange::Kind::Broke: return "broke";
    case TestChange::Kind::Fixed: return "fixed";
    case TestChange::Kind::StillFailing: return "still failing";
    case TestChange::Kind::Flaky: return "flaky";
    case TestChange::Kind::New: return "new";
    case TestChange::Kind::Same: return "same";
    }
    return "?";
}

std::vector<TestChange> compareBuilds(const std::vector<BuildRecord>& builds, size_t index) {
    std::vector<TestChange> out;
    if (index >= builds.size()) return out;
    for (const TestRecord& t : builds[index].tests) {
        TestChange c;
        c.id = t.id, c.message = t.message, c.seconds = t.seconds;
        const TestRecord* before = nullptr;
        std::vector<double> times;
        std::string lastGood;
        for (size_t i = index; i-- > 0;) {
            if (builds[i].system != builds[index].system) continue;
            const TestRecord* old = builds[i].find(t.id);
            if (!old) continue;
            if (!before) before = old, c.since = builds[i].label();
            if (lastGood.empty() && !failed(*old)) lastGood = builds[i].label();
            if (!failed(*old) && times.size() < 5) times.push_back(old->seconds);
        }
        std::sort(times.begin(), times.end());
        if (!times.empty()) c.before = times[times.size() / 2];
        if (failed(t)) {
            c.kind = before && failed(*before) ? TestChange::Kind::StillFailing : TestChange::Kind::Broke;
            c.since = lastGood;
        } else if (t.state == TestState::Flaky) c.kind = TestChange::Kind::Flaky;
        else if (!before) c.kind = TestChange::Kind::New;
        else c.kind = failed(*before) ? TestChange::Kind::Fixed : TestChange::Kind::Same;
        out.push_back(std::move(c));
    }
    const auto rank = [](TestChange::Kind k) {
        using K = TestChange::Kind;
        return k == K::Broke ? 0 : k == K::StillFailing ? 1 : k == K::Flaky ? 2 : k == K::Fixed ? 3 : k == K::New ? 4 : 5;
    };
    std::stable_sort(out.begin(), out.end(), [&](const TestChange& a, const TestChange& b) { return rank(a.kind) < rank(b.kind); });
    return out;
}

bool PerfSeries::has(const PerfMetric& metric) const {
    return std::any_of(points.begin(), points.end(), [&](const Point& p) { return perfValue(p.perf->values, metric.key) != nullptr; });
}
bool PerfSeries::failed(size_t point, const PerfMetric& metric, const PerfTest& test) const {
    const double* now = perfValue(points[point].perf->values, metric.key);
    if (!points[point].perf->failed || !now) return false;
    const auto only = [&](const PerfValues& all) {
        const double* v = perfValue(all, metric.key);
        return v ? PerfValues{{metric.key, *v}} : PerfValues{};
    };
    PerfTest one;
    one.slower = test.slower, one.budgets = only(test.budgets);
    std::vector<PerfValues> before;
    for (size_t i = point; i-- > 0 && before.size() < 5;) {
        if (!points[i].perf->failed) before.push_back(only(points[i].perf->values));
        if (points[i].perf->accepted) break;
    }
    return !perfProblems(one, {{metric.key, *now}}, before).empty();
}
std::vector<PerfSeries> perfSeries(const std::vector<BuildRecord>& builds, const std::string& id) {
    std::vector<PerfSeries> out;
    for (size_t i = builds.size(); i-- > 0;) // the newest says which settings count
        for (const PerfRecord& p : builds[i].perf) {
            if (!id.empty() && p.id != id) continue;
            auto it = std::find_if(out.begin(), out.end(), [&](const PerfSeries& s) { return s.id == p.id && s.pc == p.pc; });
            if (it == out.end()) it = out.insert(it, PerfSeries{p.id, p.pc, {}});
            if (it->points.empty() || it->points[0].perf->settings == p.settings) it->points.push_back({&builds[i], &p});
        }
    for (PerfSeries& s : out) std::reverse(s.points.begin(), s.points.end());
    std::sort(out.begin(), out.end(), [](const PerfSeries& a, const PerfSeries& b) { return a.id != b.id ? a.id < b.id : a.pc < b.pc; });
    return out;
}

namespace {
// One value over the builds, from 0 up: a line, the budget dashed, what failed marked with a cross
std::string chart(const PerfSeries& series, const PerfMetric& m, const PerfTest& test) {
    const double* budget = perfValue(test.budgets, m.key);
    constexpr double kWidth = 340.0, kHeight = 130.0, kTop = 10.0, kLeft = 6.0;
    double most = budget ? *budget : 0.0, last = 0.0;
    for (const PerfSeries::Point& p : series.points)
        if (const double* v = perfValue(p.perf->values, m.key)) most = std::max(most, *v), last = *v;
    most = most > 0.0 ? most * 1.1 : 1.0;
    const double step = series.points.size() > 1 ? (kWidth - 2.0 * kLeft) / static_cast<double>(series.points.size() - 1) : 0.0;
    const auto xy = [&](size_t i, double v) { return std::pair(series.points.size() > 1 ? kLeft + step * static_cast<double>(i) : kWidth * 0.5, kTop + (kHeight - kTop) * (1.0 - v / most)); };
    std::string line, marks;
    for (size_t i = 0; i < series.points.size(); ++i) {
        const PerfSeries::Point& p = series.points[i];
        const double* v = perfValue(p.perf->values, m.key);
        if (!v) continue;
        const auto [px, py] = xy(i, *v);
        const std::string x = number(px, "%.1f"), y = number(py, "%.1f");
        line += (line.empty() ? "M" : "L") + x + " " + y;
        const bool failed = series.failed(i, m, test);
        marks += "<g>" + (failed ? "<path class=\"cross\" d=\"M" + number(px - 4, "%.1f") + " " + number(py - 4, "%.1f") + "l8 8m0 -8l-8 8\"/>" : "<circle class=\"dot\" cx=\"" + x + "\" cy=\"" + y + "\" r=\"4\"/>") +
                 "<circle class=\"hit\" cx=\"" + x + "\" cy=\"" + y + "\" r=\"" + number(std::clamp(step * 0.5, 4.0, 12.0), "%.1f") + "\"/><title>" + html(p.build->label() + "\n" + perfText(m, *v) + (failed ? "\nfailed" : p.perf->accepted ? "\naccepted" : "") + "\n" + p.perf->date) + "</title></g>";
    }
    std::string out = "<figure><figcaption>" + html(m.name) + " <b>" + html(perfText(m, last)) + "</b>";
    if (budget) out += "<span class=\"dim\"> budget " + html(perfText(m, *budget)) + "</span>";
    out += "</figcaption><svg viewBox=\"0 0 340 136\" role=\"img\" aria-label=\"" + html(m.name) + " over the builds\"><path class=\"axis\" d=\"M0 130H340\"/>";
    if (budget) {
        const std::string y = number(xy(0, *budget).second, "%.1f");
        out += "<path class=\"budget\" d=\"M0 " + y + "H340\"/>";
    }
    return out + "<path class=\"line\" d=\"" + line + "\"/>" + marks + "</svg></figure>\n";
}

// Of the newest build of a series: which parts of the game its hitches went into
std::string blamedTable(const PerfSeries& series) {
    const PerfRecord& last = *series.points.back().perf;
    if (last.blamed.empty()) return {};
    std::string out = "<p>Hitches of " + html(series.points.back().build->label()) + " (all its runs), by what took the time</p>\n<div class=\"wide\"><table class=\"list\"><tr><th>Part of the game</th><th>Hitches</th>"
                      "<th>In the worst</th><th>A normal frame</th><th>That frame</th></tr>\n";
    for (const HitchSystem& s : last.blamed)
        out += "<tr><th>" + html(s.name.empty() ? "outside the timed parts" : s.name) + "</th><td>" + std::to_string(s.count) + "</td><td>" + number(s.ms, "%.1f") + " ms</td><td>" + number(s.usual, "%.1f") +
               " ms</td><td>" + number(s.frame, "%.0f") + " ms at " + number(s.at, "%.1f") + " s</td></tr>\n";
    return out + "</table></div>\n";
}

std::string charts(const std::vector<BuildRecord>& builds, const std::vector<PerfTest>& tests) {
    std::string out;
    for (const PerfSeries& s : perfSeries(builds)) {
        const auto test = std::find_if(tests.begin(), tests.end(), [&](const PerfTest& t) { return "performance " + t.name == s.id; });
        out += "<h3>" + html(s.id) + "<span class=\"dim\"> " + html(s.pc) + "</span></h3>\n<div class=\"charts\">\n";
        std::string head, rows;
        for (const PerfMetric& m : kPerfMetrics) {
            if (!s.has(m)) continue;
            out += chart(s, m, test == tests.end() ? PerfTest{} : *test);
            head += "<th>" + html(m.name) + "</th>";
        }
        for (size_t i = s.points.size(); i-- > 0;) {
            rows += "<tr><th>" + html(s.points[i].build->label()) + (s.points[i].perf->failed ? " (failed)" : "") + "</th>";
            for (const PerfMetric& m : kPerfMetrics)
                if (const double* v = perfValue(s.points[i].perf->values, m.key); s.has(m)) rows += "<td>" + (v ? html(perfText(m, *v)) : std::string()) + "</td>";
            rows += "</tr>\n";
        }
        out += "</div>\n" + blamedTable(s) + "<details><summary>All numbers</summary><div class=\"wide\"><table class=\"list\"><tr><th>Build</th>" + head + "</tr>\n" + rows + "</table></div></details>\n";
    }
    return out.empty() ? out : "<h2>Performance</h2>\n<p class=\"dim\">One point per build, the newest on the right. A cross failed, a dashed line is the budget. Point at one for its build.</p>\n" + out;
}
} // namespace

std::string htmlReport(const std::string& game, const std::vector<BuildRecord>& builds, const std::vector<PerfTest>& tests, size_t lastBuilds) {
    const auto cell = [](const TestRecord* t, const std::string& build) {
        if (!t) return std::string("<td class=\"none\"></td>");
        const bool bad = t->state == TestState::Failed, flaky = t->state == TestState::Flaky;
        std::string about = build + ": " + testStateName(t->state) + ", " + number(t->seconds, "%.1f") + " s";
        if (t->runs > 1) about += ", " + std::to_string(t->failedRuns) + " of " + std::to_string(t->runs) + " runs failed";
        if (!t->message.empty()) about += "\n" + t->message;
        // A sign as well as a color
        return std::string("<td class=\"") + (bad ? "bad" : flaky ? "flaky" : "good") + "\" title=\"" + html(about) + "\"><span>" + (bad ? "&#10005;" : flaky ? "~" : "&#10003;") + "</span></td>";
    };
    std::string out = "<!DOCTYPE html>\n<html lang=\"en\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width\"><title>" + html(game) + " tests</title>\n<style>\n"
        ":root{color-scheme:light dark;--page:#fff;--text:#191919;--dim:#666;--line:#e4e4e4;--good:#0aac23;--warn:#fbb315;--bad:#dc3c3d;--on:#fff;--accent:#2a78d6}\n"
        "@media(prefers-color-scheme:dark){:root{--page:#191919;--text:#efefef;--dim:#9c9c9c;--line:#383838;--accent:#3987e5}}\n"
        "h3{font-size:15px;margin:20px 0 8px}.charts{display:grid;grid-template-columns:repeat(auto-fill,minmax(280px,1fr));gap:20px 28px}figure{margin:0}figcaption b{font-size:17px}svg{display:block;width:100%;overflow:visible}\n"
        ".line{fill:none;stroke:var(--accent);stroke-width:2;stroke-linejoin:round}.dot{fill:var(--accent);stroke:var(--page);stroke-width:2}.cross{stroke:var(--bad);stroke-width:2.5;fill:none}.hit{fill:transparent}g:hover .dot{stroke:var(--accent)}\n"
        ".axis{stroke:var(--line)}.budget{stroke:var(--dim);stroke-dasharray:5 4}summary{cursor:pointer;margin-top:12px}\n"
        "body{background:var(--page);color:var(--text);font:15px/1.5 system-ui,sans-serif;margin:0 auto;max-width:1200px;padding:32px 24px}\n"
        "h1{font-size:24px;margin:0}h2{font-size:17px;margin:32px 0 8px}p{margin:4px 0}.dim{color:var(--dim)}\n"
        ".sum{display:flex;gap:32px;flex-wrap:wrap;margin-top:20px}.sum b{display:block;font-size:30px;line-height:1.2}\n"
        "table{border-collapse:collapse}.wide{overflow-x:auto}th{text-align:left;font-weight:400;padding:3px 16px 3px 0;white-space:nowrap}\n"
        ".list td,.list th{border-top:1px solid var(--line);padding:6px 20px 6px 0;vertical-align:top;overflow-wrap:anywhere}\n"
        ".grid td{padding:1px;text-align:center}.grid span{display:block;width:20px;height:20px;border-radius:4px;font-size:12px;line-height:20px;color:var(--on)}\n"
        ".good span{background:var(--good)}.flaky span{background:var(--warn);color:#191919;font-weight:700}.bad span{background:var(--bad)}\n"
        ".grid td.num{text-align:right;padding-left:16px;font-variant-numeric:tabular-nums;white-space:nowrap}\n"
        ".key{display:inline-flex;gap:6px;align-items:center;margin-right:16px}.key span{display:inline-block;width:20px;height:20px;border-radius:4px;font-size:12px;line-height:20px;text-align:center;color:var(--on)}\n"
        "</style></head><body>\n<h1>" + html(game) + "</h1>\n";
    if (builds.empty()) return out + "<p>No test results yet.</p>\n</body></html>\n";
    // Results of several systems in one folder: a section each, or a failure on one of them would look like one that comes and goes
    std::vector<std::string> systems;
    for (const BuildRecord& b : builds)
        if (std::find(systems.begin(), systems.end(), b.system) == systems.end()) systems.push_back(b.system);
    for (const std::string& system : systems) {
        std::vector<BuildRecord> mine;
        for (const BuildRecord& b : builds)
            if (b.system == system) mine.push_back(b);
        const BuildRecord& last = mine.back();
        const std::vector<TestChange> changes = compareBuilds(mine, mine.size() - 1);
        const auto count = [&](TestState s) { return std::to_string(std::count_if(last.tests.begin(), last.tests.end(), [&](const TestRecord& t) { return t.state == s; })); };
        if (systems.size() > 1) out += "<h2>" + html(system.empty() ? "Unknown system" : system) + "</h2>\n";
        out += "<p>Build " + html(last.label()) + "<span class=\"dim\"> " + html((systems.size() > 1 || system.empty() ? "" : system + ", ") + last.last) + "</span></p>\n";
        out += "<div class=\"sum\"><div><b>" + count(TestState::Failed) + "</b>failed</div><div><b>" + count(TestState::Flaky) + "</b>flaky</div><div><b>" + count(TestState::Passed) + "</b>passed</div></div>\n";
        std::string rows;
        for (const TestChange& c : changes) {
            if (c.kind == TestChange::Kind::Same && !c.slower()) continue;
            if (c.kind == TestChange::Kind::New && mine.size() == 1) continue;
            std::string about = html(c.message);
            if ((c.kind == TestChange::Kind::Broke || c.kind == TestChange::Kind::StillFailing) && !c.since.empty()) about += "<p class=\"dim\">Last passed in " + html(c.since) + "</p>";
            if (c.slower()) about += "<p>Takes " + number(c.seconds, "%.1f") + " s, before " + number(c.before, "%.1f") + " s</p>";
            rows += std::string("<tr><th>") + (c.kind == TestChange::Kind::Same ? "slower" : changeName(c.kind)) + "</th><td>" + html(c.id) + "</td><td>" + about + "</td></tr>\n";
        }
        out += "<h2>What changed</h2>\n" + (rows.empty() ? std::string("<p>Nothing since the build before.</p>\n") : "<table class=\"list\">" + rows + "</table>\n");
        std::set<std::string> ids;
        const size_t from = mine.size() > lastBuilds ? mine.size() - lastBuilds : 0;
        for (size_t i = from; i < mine.size(); ++i)
            for (const TestRecord& t : mine[i].tests) ids.insert(t.id);
        out += "<h2>The last " + std::to_string(mine.size() - from) + " build(s)</h2>\n<p class=\"dim\">One column per build, the newest on the right. Point at a square for its build and why it failed.</p>\n"
               "<p><span class=\"key good\"><span>&#10003;</span>passed</span><span class=\"key flaky\"><span>~</span>flaky</span><span class=\"key bad\"><span>&#10005;</span>failed</span></p>\n<div class=\"wide\"><table class=\"grid\">\n";
        for (const std::string& id : ids) {
            out += "<tr><th>" + html(id) + "</th>";
            const TestRecord* newest = nullptr;
            for (size_t i = from; i < mine.size(); ++i) {
                const TestRecord* t = mine[i].find(id);
                if (t) newest = t;
                out += cell(t, mine[i].label());
            }
            out += "<td class=\"num dim\">" + (newest ? number(newest->seconds, "%.1f") + " s" : std::string()) + "</td></tr>\n";
        }
        out += "</table></div>\n" + charts({mine.begin() + static_cast<std::ptrdiff_t>(from), mine.end()}, tests);
    }
    return out + "</body></html>\n";
}

} // namespace mkqa
