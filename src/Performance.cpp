#include "mkqa/Performance.h"

#include "mkqa/Triage.h"

#include <mkcontract/Files.h>
#include <mkcontract/Text.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace mkqa {
namespace {

std::string number(double v) {
    char s[32];
    std::snprintf(s, sizeof(s), "%g", v);
    return s;
}

bool readNumber(const std::string& s, double& out) {
    char* end = nullptr;
    out = std::strtod(s.c_str(), &end);
    return !s.empty() && end == s.c_str() + s.size() && std::isfinite(out) && out >= 0.0;
}

// " avg=8.25ms" → 8.25
bool field(const std::string& line, const char* name, double& out) {
    const std::string key = std::string(" ") + name + "=";
    const size_t at = line.find(key);
    if (at == std::string::npos) return false;
    out = std::strtod(line.c_str() + at + key.size(), nullptr);
    return true;
}

// The value of a "cpu         Intel(R) ..." line of benchmark.txt
std::string reportLine(const std::string& report, const std::string& key) {
    for (const std::string& line : mkcontract::splitLines(report))
        if (line.rfind(key + " ", 0) == 0) return mkcontract::trim(line.substr(key.size()));
    return {};
}

std::vector<std::string> wordsOf(const std::string& line) { return line.empty() || line[0] == '#' || line[0] == '@' ? std::vector<std::string>() : mkcontract::splitWords(line); }

} // namespace

const PerfMetric* perfMetric(const std::string& key) {
    for (const PerfMetric& m : kPerfMetrics)
        if (key == m.key) return &m;
    return nullptr;
}

std::string perfText(const PerfMetric& m, double value) {
    char s[48];
    std::snprintf(s, sizeof(s), "%.*f%s%s", m.digits, value, *m.unit ? " " : "", m.unit);
    return s;
}

const double* perfValue(const PerfValues& values, const std::string& key) {
    for (const auto& [k, v] : values)
        if (k == key) return &v;
    return nullptr;
}

std::string PerfTest::settings() const {
    std::string s = "seconds " + number(seconds) + " warmup " + number(warmup) + " seed " + std::to_string(seed) + " size " + std::to_string(width) + "x" + std::to_string(height);
    if (quality >= 0) s += " quality " + std::to_string(quality);
    if (!scene.empty()) s += " scene " + scene;
    return s;
}

std::string perfFile(const Project& project) { return mkcontract::joinPath(qaFolder(project), "performance.txt"); }

std::vector<PerfTest> parsePerfTests(const std::string& text, std::vector<std::string>* problems) {
    std::vector<PerfTest> tests;
    const std::vector<std::string> lines = mkcontract::splitLines(text);
    const auto bad = [&](const std::string& line, const std::string& why) {
        if (problems) problems->push_back("\"" + line + "\": " + why);
    };
    for (const std::string& line : lines) {
        const std::vector<std::string> w = wordsOf(line);
        if (w.empty() || w[0] != "run") continue;
        if (w.size() < 2 || std::any_of(tests.begin(), tests.end(), [&](const PerfTest& t) { return t.name == w[1]; })) {
            bad(line, w.size() < 2 ? "it needs a name" : "there is one of that name");
            continue;
        }
        PerfTest t;
        t.name = w[1];
        for (size_t i = 2; i < w.size(); i += 2) {
            const std::string value = i + 1 < w.size() ? w[i + 1] : std::string();
            double v = 0.0;
            const bool isNumber = readNumber(value, v);
            unsigned x = 0, y = 0;
            if (w[i] == "scene" && !value.empty()) t.scene = value;
            else if (w[i] == "size" && std::sscanf(value.c_str(), "%ux%u", &x, &y) == 2 && x >= 64 && y >= 64 && x <= 16384 && y <= 16384) t.width = x, t.height = y;
            else if (w[i] == "seconds" && isNumber && v >= 1.0) t.seconds = std::min(v, 3600.0);
            else if (w[i] == "warmup" && isNumber) t.warmup = std::min(v, 3600.0);
            else if (w[i] == "seed" && isNumber) t.seed = std::strtoull(value.c_str(), nullptr, 10);
            else if (w[i] == "quality" && isNumber && v <= 2.0) t.quality = static_cast<int>(v);
            else if (w[i] == "runs" && isNumber && v >= 1.0) t.runs = static_cast<unsigned>(std::min(v, 99.0));
            else bad(line, "cannot read \"" + w[i] + (value.empty() ? "" : " " + value) + "\"");
        }
        tests.push_back(std::move(t));
    }
    // The ones for every run first: a run's own say more
    for (const bool own : {false, true})
        for (const std::string& line : lines) {
            const std::vector<std::string> w = wordsOf(line);
            if (w.empty() || w[0] == "run") continue;
            const bool budget = w[0] == "budget", slower = w[0] == "slower";
            if (!budget && !slower) {
                if (!own) bad(line, "unknown word");
                continue;
            }
            const size_t usual = budget ? 3 : 2;
            if (w.size() != usual && w.size() != usual + 1) {
                if (!own) bad(line, budget ? "it is budget [<run>] <value> <limit>" : "it is slower [<run>] <percent>");
                continue;
            }
            if ((w.size() == usual + 1) != own) continue;
            double v = 0.0;
            const bool known = !budget || perfMetric(w[w.size() - 2]);
            if (!known || !readNumber(w.back(), v)) {
                bad(line, !known ? "there is no value " + w[w.size() - 2] : w.back() + " is not a number");
                continue;
            }
            bool found = false;
            for (PerfTest& t : tests) {
                if (own && t.name != w[1]) continue;
                found = true;
                if (slower) t.slower = v;
                else if (const auto it = std::find_if(t.budgets.begin(), t.budgets.end(), [&](const auto& b) { return b.first == w[w.size() - 2]; }); it != t.budgets.end()) it->second = v;
                else t.budgets.emplace_back(w[w.size() - 2], v);
            }
            if (own && !found) bad(line, "there is no run " + w[1]);
        }
    return tests;
}

std::vector<PerfTest> readPerfTests(const Project& project, std::vector<std::string>* problems) {
    std::string text;
    if (!project.valid || !mkcontract::readFile(perfFile(project), text)) return {};
    return parsePerfTests(text, problems);
}

namespace {
std::vector<std::string> allLines(const std::string& text) { // with the empty ones
    std::vector<std::string> out;
    for (size_t at = 0; at < text.size();) {
        const size_t end = std::min(text.find('\n', at), text.size());
        out.push_back(text.substr(at, end - at));
        if (!out.back().empty() && out.back().back() == '\r') out.back().pop_back();
        at = end + 1;
    }
    return out;
}
std::string joined(const std::vector<std::string>& lines, const char* end) {
    std::string out;
    for (const std::string& l : lines) out += l + end;
    return out;
}
} // namespace

std::string withBudget(const std::string& text, const std::string& run, const std::string& metric, const std::string& limit) {
    std::vector<std::string> lines = allLines(text);
    size_t after = lines.size();
    bool done = false;
    for (size_t i = 0; i < lines.size(); ++i) {
        const std::vector<std::string> w = wordsOf(mkcontract::trim(lines[i]));
        if (w.size() > 1 && (w[0] == "run" || (w[0] == "budget" && w.size() == 4)) && w[1] == run) after = i + 1;
        if (w.size() != 4 || w[0] != "budget" || w[1] != run || w[2] != metric) continue;
        if (limit.empty() || done) {
            lines.erase(lines.begin() + static_cast<std::ptrdiff_t>(i--));
            after = std::min(after, lines.size());
        } else lines[i] = "budget " + run + " " + metric + " " + limit;
        done = true;
    }
    if (!done && !limit.empty()) lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(after), "budget " + run + " " + metric + " " + limit);
    return joined(lines, text.find("\r\n") != std::string::npos ? "\r\n" : "\n");
}

std::string withPerfRun(const std::string& text, const std::string& name) {
    std::string out = text;
    if (out.empty())
        out = "# Performance tests (MkQA): the game's --benchmark against budgets and the builds before\n"
              "#   run <name> [scene <file>] [seconds 10] [warmup 3] [seed 1] [size 1280x720] [quality 0-2] [runs 3]\n"
              "#   budget [<name>] <frame|p99|worst|tick|gpu|memory|gpumemory|load|allocations> <limit>\n"
              "#   slower [<name>] <percent>\n"
              "@format qa-performance 1\n";
    if (out.back() != '\n') out += '\n';
    return out + "run " + name + " seconds 10\n";
}

std::vector<std::string> perfArgs(const std::string& game, const PerfTest& t, const std::string& report) {
    std::vector<std::string> args = {game, "--benchmark", number(t.seconds), "--benchmark-warmup", number(t.warmup), "--benchmark-out", report, "--seed", std::to_string(t.seed),
                                     "--size", std::to_string(t.width), std::to_string(t.height), "--hidden", "--no-mods"};
    if (t.quality >= 0) args.push_back("--quality"), args.push_back(std::to_string(t.quality));
    if (!t.scene.empty()) args.push_back("--scene"), args.push_back(t.scene);
    return args;
}

std::vector<float> parseFrames(const std::string& text) {
    std::vector<float> out;
    const char* at = text.c_str();
    for (;;) {
        char* end = nullptr;
        const float ms = std::strtof(at, &end);
        if (end == at) return out;
        if (ms >= 0.0f) out.push_back(ms);
        at = end;
    }
}

std::vector<size_t> hitches(const std::vector<float>& frames) {
    std::vector<size_t> out;
    if (frames.empty()) return out;
    std::vector<float> sorted = frames;
    std::nth_element(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(sorted.size() / 2), sorted.end());
    const float usual = sorted[sorted.size() / 2], limit = std::max(usual * 2.0f, usual + 8.0f);
    for (size_t i = 0; i < frames.size(); ++i)
        if (frames[i] > limit) out.push_back(i);
    return out;
}

ZoneFrames parseZones(const std::string& text) {
    ZoneFrames out;
    size_t at = 0;
    const auto line = [&](std::string& into) {
        if (at >= text.size()) return false;
        const size_t end = std::min(text.find('\n', at), text.size());
        into = text.substr(at, end - at);
        if (!into.empty() && into.back() == '\r') into.pop_back();
        at = end + 1;
        return true;
    };
    std::string one;
    if (!line(one) || one.empty()) return out;
    for (size_t from = 0; from <= one.size();) {
        const size_t end = std::min(one.find('\t', from), one.size());
        out.names.push_back(one.substr(from, end - from));
        from = end + 1;
    }
    while (line(one)) {
        std::vector<float> values = parseFrames(one); // numbers with white space between them, too
        values.resize(out.names.size(), 0.0f);        // a part that hadn't run yet
        out.frames.push_back(std::move(values));
    }
    return out;
}

namespace {
float median(std::vector<float>& values) {
    if (values.empty()) return 0.0f;
    std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(values.size() / 2), values.end());
    return values[values.size() / 2];
}
} // namespace

std::vector<HitchBlame> blameHitches(const std::vector<float>& frames, const ZoneFrames& zones) {
    std::vector<HitchBlame> out;
    const std::vector<size_t> slow = hitches(frames);
    if (slow.empty() || zones.names.empty() || zones.frames.size() != frames.size()) return out;
    // A column per part, and one more for what no part took
    const size_t count = zones.names.size();
    std::vector<float> column(frames.size()), usual(count + 1);
    const auto value = [&](size_t frame, size_t part) {
        if (part < count) return zones.frames[frame][part];
        float timed = 0.0f;
        for (const float v : zones.frames[frame]) timed += v;
        return std::max(0.0f, frames[frame] - timed);
    };
    for (size_t part = 0; part <= count; ++part) {
        for (size_t i = 0; i < frames.size(); ++i) column[i] = value(i, part);
        usual[part] = median(column);
    }
    for (const size_t frame : slow) {
        size_t worst = 0;
        for (size_t part = 1; part <= count; ++part)
            if (value(frame, part) - usual[part] > value(frame, worst) - usual[worst]) worst = part;
        out.push_back({frame, worst < count ? zones.names[worst] : std::string(), value(frame, worst), usual[worst]});
    }
    return out;
}

namespace {
void worstFirst(std::vector<HitchSystem>& all) {
    std::stable_sort(all.begin(), all.end(), [](const HitchSystem& a, const HitchSystem& b) { return a.ms - a.usual > b.ms - b.usual; });
}
} // namespace

void addHitchSystems(std::vector<HitchSystem>& to, const std::vector<HitchSystem>& more) {
    for (const HitchSystem& m : more) {
        const auto it = std::find_if(to.begin(), to.end(), [&](const HitchSystem& s) { return s.name == m.name; });
        if (it == to.end()) {
            to.push_back(m);
            continue;
        }
        const unsigned count = it->count + m.count;
        if (m.ms - m.usual > it->ms - it->usual) *it = m;
        it->count = count;
    }
    worstFirst(to);
}

std::vector<HitchSystem> hitchSystems(const std::vector<float>& frames, const std::vector<HitchBlame>& blames) {
    std::vector<HitchSystem> out;
    double seconds = 0.0;
    size_t next = 0;
    for (const HitchBlame& b : blames) {
        for (; next < b.frame && next < frames.size(); ++next) seconds += frames[next] / 1000.0;
        addHitchSystems(out, {{b.name, 1, b.ms, b.usual, frames[b.frame], static_cast<float>(seconds)}});
    }
    return out;
}

std::string hitchText(const HitchSystem& s) {
    char rest[160];
    std::snprintf(rest, sizeof(rest), ": %.1f ms (a normal frame: %.1f ms), in %u hitch(es), the worst frame %.0f ms at %.1f s", static_cast<double>(s.ms), static_cast<double>(s.usual), s.count,
                  static_cast<double>(s.frame), static_cast<double>(s.at));
    return (s.name.empty() ? std::string("outside the timed parts") : s.name) + rest;
}

bool parsePerfRun(const std::string& output, const std::string& report, PerfRun& out) {
    out = {};
    size_t at = output.rfind("\nBENCHMARK ");
    if (at != std::string::npos) ++at;
    else if (output.rfind("BENCHMARK ", 0) == 0) at = 0;
    else return false;
    const std::string line = output.substr(at, output.find('\n', at) - at);
    static constexpr const char* kNames[][2] = {{"avg", "frame"}, {"p99", "p99"}, {"worst", "worst"}, {"sim", "tick"}, {"gpu", "gpu"}, {"mem", "memory"}, {"gpumem", "gpumemory"}, {"load", "load"}, {"allocs", "allocations"}};
    double frames = 0.0;
    if (!field(line, "frames", frames) || frames < 1.0) return false;
    for (const auto& [name, key] : kNames) {
        double v = 0.0;
        if (!field(line, name, v)) continue;
        if (std::string(key) == "gpu" && v == 0.0) continue; // a card without timestamps
        out.values.emplace_back(key, v);
    }
    std::string gpu = reportLine(report, "gpu"), api;
    const std::vector<std::string> parts = [&] { // "adapter | driver x | api | memory"
        std::vector<std::string> p;
        for (size_t from = 0; from <= gpu.size();) {
            const size_t end = std::min(gpu.find(" | ", from), gpu.size());
            p.push_back(mkcontract::trim(gpu.substr(from, end - from)));
            from = end + 3;
        }
        return p;
    }();
    out.pc = parts[0] + (parts.size() > 2 ? " (" + parts[2] + ")" : "");
    if (const std::string cpu = reportLine(report, "cpu"); !cpu.empty()) out.pc += ", " + cpu;
    std::replace(out.pc.begin(), out.pc.end(), '\t', ' ');
    return true;
}

PerfValues middleValues(const std::vector<PerfValues>& runs) {
    PerfValues out;
    for (const PerfMetric& m : kPerfMetrics) {
        std::vector<double> all;
        for (const PerfValues& r : runs)
            if (const double* v = perfValue(r, m.key)) all.push_back(*v);
        if (all.empty()) continue;
        std::sort(all.begin(), all.end());
        const size_t half = all.size() / 2;
        out.emplace_back(m.key, all.size() % 2 ? all[half] : (all[half - 1] + all[half]) * 0.5);
    }
    return out;
}

std::vector<std::string> perfProblems(const PerfTest& test, const PerfValues& now, const std::vector<PerfValues>& before) {
    std::vector<std::string> out, slower; // the budgets first: accepting new numbers doesn't change those
    const PerfValues usual = middleValues(before);
    for (const PerfMetric& m : kPerfMetrics) {
        const double* v = perfValue(now, m.key);
        const double* budget = perfValue(test.budgets, m.key);
        if (!v) {
            if (budget) out.push_back(std::string(m.name) + ": the game doesn't say it, so its budget can't be checked");
            continue;
        }
        if (budget && *v > *budget) out.push_back(std::string(m.name) + " " + perfText(m, *v) + " is over the budget of " + perfText(m, *budget));
        const double* old = perfValue(usual, m.key);
        if (old && test.slower > 0.0 && m.slack >= 0.0 && *v > *old * (1.0 + test.slower / 100.0) && *v > *old + m.slack)
            slower.push_back(std::string(m.name) + " " + perfText(m, *v) + ", usually " + perfText(m, *old) + (*old > 0.0 ? " (" + std::to_string(static_cast<long long>(std::lround((*v / *old - 1.0) * 100.0))) + "% more)" : ""));
    }
    out.insert(out.end(), slower.begin(), slower.end());
    return out;
}

} // namespace mkqa
