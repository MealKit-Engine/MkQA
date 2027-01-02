#include "mkqa/Balance.h"

#include <mkkit/Jobs.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <sstream>
#include <thread>

namespace mkqa {

const char* const kBalanceLimits =
    "Bots don't play like people. They don't learn, plan, bluff, work as a team or hunt for exploits, and a scripted bot doesn't react "
    "to the match at all. Read these numbers as what the rules do when nobody plays well: good for finding things that never happen, "
    "matches that never end and large differences, and for comparing two tunings. They say nothing about whether the game is fun or "
    "what skilled players will do.";

namespace {

std::string fixed(double v, int digits) {
    char text[48];
    std::snprintf(text, sizeof text, "%.*f", digits, v);
    return text;
}
double share(uint64_t part, uint64_t whole) { return whole ? 100.0 * static_cast<double>(part) / static_cast<double>(whole) : 0.0; }
// How far off a share of `n` rounds can easily be (95 percent), in points
double margin(uint64_t part, uint64_t n) {
    if (!n) return 0.0;
    const double p = static_cast<double>(part) / static_cast<double>(n);
    return 196.0 * std::sqrt(p * (1.0 - p) / static_cast<double>(n));
}
std::string rate(uint64_t won, uint64_t n) { return n ? fixed(share(won, n), 0) + "% +/-" + fixed(margin(won, n), 0) : "-"; }

std::string escaped(const std::string& s) {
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

// One table of the report, for the text and the page alike: the first cell of a row names it
struct Table {
    std::string title;
    std::vector<std::string> head;
    std::vector<std::vector<std::string>> rows;
    bool folded = false; // long lists: closed on the page, left out of the text
};

template <class Map>
std::set<std::string> keys(const Map& a, const Map& b) {
    std::set<std::string> out;
    for (const auto& entry : a) out.insert(entry.first);
    for (const auto& entry : b) out.insert(entry.first);
    return out;
}
template <class Map>
typename Map::mapped_type at(const Map& map, const std::string& key) {
    const auto it = map.find(key);
    return it == map.end() ? typename Map::mapped_type{} : it->second;
}

std::vector<Table> tables(const Project& project, const BalanceSettings& settings, const BalanceResult& result) {
    const bool ab = !settings.tuning.empty();
    const int sets = ab ? 2 : 1;
    const double tickRate = project.tickRate > 0 ? static_cast<double>(project.tickRate) : 60.0;
    std::vector<std::string> names = {"this tuning"};
    if (ab) names.push_back(settings.tuning);
    const auto head = [&](const char* first, const std::vector<std::string>& columns) {
        std::vector<std::string> out = {first};
        for (int set = 0; set < sets; ++set)
            for (const std::string& c : columns) out.push_back(ab ? c + " (" + names[set] + ")" : c);
        return out;
    };
    std::vector<Table> out;

    Table rounds{"Rounds", head("", {"result"}), {}};
    const auto row = [&](Table& table, const std::string& name, const auto& cells) {
        table.rows.push_back({name});
        for (int set = 0; set < sets; ++set)
            for (const std::string& cell : cells(result.totals[set])) table.rows.back().push_back(cell);
    };
    const auto one = [](std::string s) { return std::vector<std::string>{std::move(s)}; };
    row(rounds, "Matches", [&](const BalanceTotals& t) { return one(std::to_string(t.matches)); });
    row(rounds, "Rounds finished", [&](const BalanceTotals& t) { return one(std::to_string(t.rounds)); });
    row(rounds, "Average length (s)", [&](const BalanceTotals& t) { return one(t.rounds ? fixed(t.ticks / static_cast<double>(t.rounds) / tickRate, 1) : "-"); });
    row(rounds, "Shortest and longest (s)", [&](const BalanceTotals& t) { return one(t.rounds ? fixed(t.shortest / tickRate, 1) + " to " + fixed(t.longest / tickRate, 1) : "-"); });
    std::map<uint32_t, uint64_t> sides = result.totals[0].wins;
    sides.insert(result.totals[1].wins.begin(), result.totals[1].wins.end());
    for (const auto& [side, unused] : sides) {
        const uint32_t s = side;
        row(rounds, "Won by side " + std::to_string(s + 1), [&](const BalanceTotals& t) {
            const auto it = t.wins.find(s);
            return one(rate(it == t.wins.end() ? 0 : it->second, t.rounds));
        });
    }
    row(rounds, "Won by nobody", [&](const BalanceTotals& t) { return one(rate(t.unwon, t.rounds)); });
    out.push_back(std::move(rounds));

    Table choices{"What players started with", head("Choice", {"picked", "rounds won"}), {}};
    for (const std::string& key : keys(result.totals[0].choices, result.totals[1].choices))
        row(choices, key, [&](const BalanceTotals& t) {
            const BalanceTotals::Choice c = at(t.choices, key);
            return std::vector<std::string>{std::to_string(c.picked), rate(c.won, c.rounds)};
        });
    if (!choices.rows.empty()) out.push_back(std::move(choices));

    Table events{"What happened", head("Event", {"per match", "matches with it"}), {}};
    for (const std::string& key : keys(result.totals[0].events, result.totals[1].events))
        row(events, key, [&](const BalanceTotals& t) {
            const BalanceTotals::Event e = at(t.events, key);
            return std::vector<std::string>{t.matches ? fixed(static_cast<double>(e.times) / t.matches, 2) : "-", fixed(share(e.matches, t.matches), 0) + "%"};
        });
    if (!events.rows.empty()) out.push_back(std::move(events));

    Table values{"Numbers of the state at the end of a match", head("Value", {"average", "lowest", "highest"}), {}, true};
    for (const std::string& key : keys(result.totals[0].values, result.totals[1].values))
        row(values, key, [&](const BalanceTotals& t) {
            const auto it = t.values.find(key);
            if (it == t.values.end()) return std::vector<std::string>{"-", "-", "-"};
            return std::vector<std::string>{fixed(it->second.sum / t.matches, 2), fixed(it->second.low, 2), fixed(it->second.high, 2)};
        });
    if (!values.rows.empty()) out.push_back(std::move(values));
    return out;
}

std::string about(const BalanceSettings& s, const BalanceResult& r) {
    std::string out = std::to_string(s.matches) + " matches of " + fixed(s.seconds, 0) + " s with " + std::to_string(s.players) + " bots, seeds " +
                      std::to_string(s.seed) + " to " + std::to_string(s.seed + s.matches - 1);
    if (!s.scene.empty()) out += ", " + s.scene;
    if (!s.tuning.empty()) out += ", compared with " + s.tuning;
    if (r.failed) out += ". " + std::to_string(r.failed) + " failed";
    return out;
}

} // namespace

BalanceMatch parseBalanceMatch(const std::string& output) {
    BalanceMatch match;
    std::istringstream lines(output);
    for (std::string line; std::getline(lines, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::istringstream words(line);
        std::string kind;
        words >> kind;
        if (kind == "STATE") {
            std::string path, text;
            if (!(words >> path >> text)) continue;
            char* end = nullptr;
            const double value = std::strtod(text.c_str(), &end);
            if (end == text.c_str() || *end || !std::isfinite(value) || value >= 4294967295.0) continue; // "none" marks aren't numbers
            match.values[path] += value;
        } else if (kind == "ROUND") {
            uint32_t number = 0;
            std::string word, winner, slots;
            BalanceMatch::Round round;
            if (!(words >> number >> word >> round.ticks >> word >> winner)) continue;
            if (winner != "-") round.winner = std::atoi(winner.c_str());
            if (words >> word >> slots && word == "slots") round.winners = static_cast<uint32_t>(std::strtoul(slots.c_str(), nullptr, 10));
            else if (round.winner >= 0 && round.winner < 32) round.winners = 1u << round.winner; // without teams the side is the player
            match.rounds.push_back(round);
        } else if (kind == "EVENT") {
            std::string name;
            uint64_t times = 0;
            if (words >> name >> times) match.events.emplace_back(name, times);
        } else if (kind == "PICK") {
            BalanceMatch::Pick pick;
            std::string field, value;
            if (words >> pick.player >> field >> value) match.picks.push_back({pick.player, field + " " + value});
        } else if (kind == "FINAL") {
            std::string word;
            while (words >> word)
                if (word.rfind("hash=", 0) == 0) match.hash = word.substr(5);
        }
    }
    return match;
}

void BalanceTotals::add(const BalanceMatch& match) {
    for (const auto& pick : match.picks) {
        Choice& c = choices[pick.choice];
        ++c.picked;
        for (const BalanceMatch::Round& r : match.rounds) {
            ++c.rounds;
            if (pick.player < 32 && (r.winners >> pick.player & 1u)) ++c.won;
        }
    }
    for (const BalanceMatch::Round& r : match.rounds) {
        shortest = rounds ? std::min(shortest, r.ticks) : r.ticks;
        longest = std::max(longest, r.ticks);
        ticks += r.ticks;
        ++rounds;
        if (r.winner < 0) ++unwon;
        else ++wins[static_cast<uint32_t>(r.winner)];
    }
    for (const auto& [name, times] : match.events) {
        Event& e = events[name];
        e.times += times;
        e.matches += times > 0;
    }
    // A value a match didn't print (an empty list) was 0 there
    for (auto& [name, range] : values)
        if (!match.values.count(name)) range.low = std::min(range.low, 0.0), range.high = std::max(range.high, 0.0);
    for (const auto& [name, value] : match.values) {
        const auto [it, fresh] = values.try_emplace(name, Range{0.0, value, value});
        if (fresh && matches) it->second.low = std::min(value, 0.0), it->second.high = std::max(value, 0.0);
        it->second.sum += value;
        it->second.low = std::min(it->second.low, value);
        it->second.high = std::max(it->second.high, value);
    }
    ++matches;
    outcomes.insert(match.hash);
}

std::vector<std::string> balanceArgs(const Project& project, const std::string& headless, const BalanceSettings& settings, uint64_t seed, bool compared) {
    const double tickRate = project.tickRate > 0 ? static_cast<double>(project.tickRate) : 60.0;
    const auto ticks = static_cast<uint64_t>(std::max(1.0, std::round(settings.seconds * tickRate)));
    std::vector<std::string> args = {headless, "--seed", std::to_string(seed), "--exit-tick", std::to_string(ticks), "--bots", std::to_string(settings.players),
                                     "--vary", "--final-state", "--threads", "1", "--project", project.directory};
    if (!settings.scene.empty()) args.insert(args.end(), {"--scene", settings.scene});
    if (compared) args.insert(args.end(), {"--tuning", settings.tuning});
    return args;
}

BalanceResult runBalance(const Project& project, const std::string& headless, const BalanceSettings& settings, const std::function<bool()>& stopRequested,
                         const std::function<void(size_t done, size_t of)>& progress) {
    BalanceResult result;
    const size_t of = static_cast<size_t>(settings.matches) * (settings.tuning.empty() ? 1 : 2);
    std::vector<BalanceMatch> matches(of);
    std::vector<char> ran(of, 0);
    std::atomic<size_t> next{0}, done{0};
    std::atomic<bool> stop{false};
    std::mutex mutex;
    size_t firstFailed = of;
    const auto work = [&] {
        for (size_t i = next++; i < of && !stop; i = next++) {
            mkkit::RunOptions options;
            options.stop = mkkit::StopMode::Kill;
            options.timeoutSeconds = settings.timeoutSeconds;
            options.stopRequested = [&] { return stop.load(); };
            const bool compared = i >= settings.matches;
            const mkkit::RunResult run = mkkit::runProgram(balanceArgs(project, headless, settings, settings.seed + i % settings.matches, compared), options);
            if (run.stopped && !run.timedOut) break;
            BalanceMatch match = parseBalanceMatch(run.output);
            if (run.exitCode == 0 && !run.timedOut && !match.hash.empty()) matches[i] = std::move(match), ran[i] = 1;
            else {
                const std::lock_guard<std::mutex> lock(mutex);
                ++result.failed;
                if (i < firstFailed) {
                    firstFailed = i;
                    result.error = (run.timedOut ? "ran longer than " + std::to_string(settings.timeoutSeconds) + " s\n" : std::string()) +
                                   (run.output.size() > 600 ? run.output.substr(run.output.size() - 600) : run.output);
                }
            }
            ++done;
        }
    };
    // One thread a match and a match a core gets through the most matches; the results don't depend on either
    const size_t cores = std::clamp<size_t>(std::thread::hardware_concurrency(), 1, 16);
    const size_t jobs = std::min<size_t>(settings.jobs ? settings.jobs : cores, of);
    std::vector<std::thread> threads;
    std::atomic<size_t> working{jobs};
    for (size_t t = 0; t < jobs; ++t) threads.emplace_back([&] { work(), --working; });
    size_t told = 0;
    while (working) {
        if (!stop && stopRequested && stopRequested()) stop = true;
        if (progress && done != told) told = done, progress(told, of);
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
    for (std::thread& t : threads) t.join();
    if (progress && done != told) progress(done, of);
    result.stopped = stop;
    for (size_t i = 0; i < of; ++i) // in seed order, so the same runs give the same report
        if (ran[i]) result.totals[i >= settings.matches].add(matches[i]);
    return result;
}

std::vector<std::string> balanceNotes(const BalanceSettings& settings, const BalanceResult& result) {
    std::vector<std::string> notes;
    const BalanceTotals& t = result.totals[0];
    if (!t.matches) return notes;
    if (t.matches > 1 && t.outcomes.size() == 1)
        notes.push_back("Every match ended exactly the same, so this is one match counted " + std::to_string(t.matches) +
                        " times: neither the seed nor the bots change anything.");
    else if (t.outcomes.size() * 2 < t.matches)
        notes.push_back("Only " + std::to_string(t.outcomes.size()) + " of " + std::to_string(t.matches) + " matches ended differently from each other.");
    if (!t.rounds) notes.push_back("No round finished: make the matches longer, or the game doesn't report its rounds (Headless::round).");
    else if (t.unwon * 2 > t.rounds) notes.push_back("Nobody won " + fixed(share(t.unwon, t.rounds), 0) + "% of the rounds.");
    // Far ahead of the best of the others, by more than chance explains
    const auto ahead = [&](const char* what, const std::vector<std::pair<std::string, std::pair<uint64_t, uint64_t>>>& all) { // name, won, of
        if (all.size() < 2) return;
        for (const auto& [name, mine] : all) {
            if (mine.second < 30) continue;
            double others = 0.0;
            for (const auto& [other, theirs] : all)
                if (other != name) others = std::max(others, share(theirs.first, theirs.second) + margin(theirs.first, theirs.second));
            if (share(mine.first, mine.second) - margin(mine.first, mine.second) > others && share(mine.first, mine.second) > others * 1.25)
                notes.push_back(std::string(what) + " " + name + " wins far more than the others: " + rate(mine.first, mine.second) + ".");
        }
    };
    std::vector<std::pair<std::string, std::pair<uint64_t, uint64_t>>> sides, choices;
    for (const auto& [side, won] : t.wins) sides.push_back({std::to_string(side + 1), {won, t.rounds}});
    for (const auto& [name, c] : t.choices) choices.push_back({name, {c.won, c.rounds}});
    ahead("Side", sides);
    ahead("Choice", choices);
    std::string never;
    for (const auto& [name, e] : t.events)
        if (!e.times) never += (never.empty() ? "" : ", ") + name;
    if (!never.empty()) notes.push_back("Never happened in any match: " + never + ".");
    if (t.events.empty()) notes.push_back("The game's events weren't counted: World has no `events` with a MEALKIT_ENUM `kind`.");
    if (settings.matches < 100) notes.push_back("With fewer than 100 matches, small differences are mostly chance.");
    return notes;
}

std::string balanceText(const Project& project, const BalanceSettings& settings, const BalanceResult& result) {
    std::string out = about(settings, result) + "\n";
    for (const std::string& note : balanceNotes(settings, result)) out += "note: " + note + "\n";
    for (const Table& table : tables(project, settings, result)) {
        if (table.folded) continue;
        std::vector<size_t> width(table.head.size(), 0);
        for (size_t i = 0; i < table.head.size(); ++i) width[i] = table.head[i].size();
        for (const auto& row : table.rows)
            for (size_t i = 0; i < row.size(); ++i) width[i] = std::max(width[i], row[i].size());
        out += "\n" + table.title + "\n";
        const auto line = [&](const std::vector<std::string>& cells) {
            std::string text;
            for (size_t i = 0; i < cells.size(); ++i) text += "  " + cells[i] + std::string(width[i] - cells[i].size(), ' ');
            out += text.substr(0, text.find_last_not_of(' ') + 1) + "\n";
        };
        line(table.head);
        for (const auto& row : table.rows) line(row);
    }
    return out + "\n" + kBalanceLimits + "\n";
}

std::string balanceHtml(const std::string& game, const Project& project, const BalanceSettings& settings, const BalanceResult& result) {
    std::string out = "<!DOCTYPE html>\n<html lang=\"en\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width\"><title>" + escaped(game) +
                      " balance</title>\n<style>\n"
                      ":root{color-scheme:light dark;--page:#fff;--text:#191919;--dim:#666;--line:#e4e4e4;--warn:#fbb315}\n"
                      "@media(prefers-color-scheme:dark){:root{--page:#191919;--text:#efefef;--dim:#9c9c9c;--line:#383838}}\n"
                      "body{background:var(--page);color:var(--text);font:15px/1.5 system-ui,sans-serif;margin:0 auto;max-width:1100px;padding:32px 24px}\n"
                      "h1{font-size:24px;margin:0}h2,summary{font-size:17px;font-weight:700;margin:28px 0 8px}summary{cursor:pointer}.dim{color:var(--dim)}\n"
                      "ul.notes{border-left:4px solid var(--warn);padding:4px 0 4px 28px;margin:20px 0}\n"
                      ".wide{overflow-x:auto}table{border-collapse:collapse;font-variant-numeric:tabular-nums}\n"
                      "th,td{text-align:left;border-top:1px solid var(--line);padding:5px 20px 5px 0;vertical-align:top}th{font-weight:400;color:var(--dim)}\n"
                      "</style></head><body>\n<h1>" + escaped(game) + " balance</h1>\n<p class=\"dim\">" + escaped(about(settings, result)) + "</p>\n";
    const std::vector<std::string> notes = balanceNotes(settings, result);
    if (!notes.empty()) {
        out += "<ul class=\"notes\">";
        for (const std::string& note : notes) out += "<li>" + escaped(note) + "</li>";
        out += "</ul>\n";
    }
    for (const Table& table : tables(project, settings, result)) {
        out += table.folded ? "<details><summary>" + escaped(table.title) + "</summary>" : "<h2>" + escaped(table.title) + "</h2>";
        out += "<div class=\"wide\"><table><tr>";
        for (const std::string& cell : table.head) out += "<th>" + escaped(cell) + "</th>";
        out += "</tr>\n";
        for (const auto& row : table.rows) {
            out += "<tr>";
            for (const std::string& cell : row) out += "<td>" + escaped(cell) + "</td>";
            out += "</tr>\n";
        }
        out += table.folded ? "</table></div></details>\n" : "</table></div>\n";
    }
    if (result.failed) out += "<details><summary>The first match that failed</summary><pre>" + escaped(result.error) + "</pre></details>\n";
    return out + "<h2>What bots can't show</h2><p>" + escaped(kBalanceLimits) + "</p>\n</body></html>\n";
}

} // namespace mkqa
