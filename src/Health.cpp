#include "mkqa/Health.h"

#include "mkqa/Triage.h"

#include <algorithm>
#include <map>
#include <set>

namespace mkqa {

std::vector<VersionHealth> versionHealth(const std::vector<Report>& reports) {
    const auto older = [](const std::string& a, const std::string& b) {
        if (a.empty() || b.empty()) return !a.empty() ? false : !b.empty(); // no version: before all
        const int c = compareVersions(a, b);
        return c != 0 ? c < 0 : a < b;
    };
    std::map<std::string, std::vector<size_t>, decltype(older)> byVersion(older);
    for (size_t i = 0; i < reports.size(); ++i)
        if (reports[i].loaded && reports[i].error.empty()) byVersion[reports[i].value("gameVersion")].push_back(i);

    std::vector<VersionHealth> out;
    std::set<std::string> seen;
    for (const auto& [version, at] : byVersion) { // oldest first
        VersionHealth v;
        v.version = version;
        std::map<std::string, size_t> places; // place → its newest report
        for (const size_t i : at) {
            const Report& r = reports[i];
            switch (r.entry.kind) {
            case Kind::Bug: ++v.bugs; break;
            case Kind::Replay: ++v.matches; break;
            case Kind::Desync: ++v.desyncs; break;
            case Kind::Crash: {
                ++v.crashes;
                if (r.crashKey.empty() || r.crashSite.empty()) break; // too little to tell one place from another
                const auto [it, fresh] = places.emplace(r.crashSite, i);
                if (!fresh && reports[it->second].entry.stamp < r.entry.stamp) it->second = i;
                break;
            }
            }
        }
        v.places = places.size();
        // In the oldest version there is nothing to compare with
        for (const auto& [place, i] : places)
            if (seen.insert(place).second && !out.empty()) v.added.push_back(i);
        out.push_back(std::move(v));
    }
    std::reverse(out.begin(), out.end());
    return out;
}

std::string healthText(const std::vector<VersionHealth>& versions, const std::vector<Report>& reports) {
    std::string out;
    for (const VersionHealth& v : versions) {
        out += (v.version.empty() ? std::string("no version") : "version " + v.version) + ": " + std::to_string(v.crashes) + " crash(es) in " +
               std::to_string(v.places) + " place(s), " + std::to_string(v.added.size()) + " new; " + std::to_string(v.bugs) + " bug report(s), " +
               std::to_string(v.desyncs) + " desync(s), " + std::to_string(v.matches) + " replay(s)\n";
        for (const size_t i : v.added) out += "     new: " + reports[i].crashSite + " (" + reports[i].entry.name + ")\n";
    }
    return out;
}

} // namespace mkqa
