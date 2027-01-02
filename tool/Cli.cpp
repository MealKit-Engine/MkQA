#include "Cli.h"

#include "mkqa/Balance.h"
#include "mkqa/Bisect.h"
#include "mkqa/Build.h"
#include "mkqa/Coverage.h"
#include "mkqa/Health.h"
#include "mkqa/History.h"
#include "mkqa/Mute.h"
#include "mkqa/Notify.h"
#include "mkqa/ProjectCheck.h"
#include "mkqa/Reports.h"
#include "mkqa/Runner.h"
#include "mkqa/Schedule.h"
#include "mkqa/Tests.h"
#include "mkqa/Triage.h"

#include <mkcontract/Files.h>
#include <mkcontract/User.h>

#include <mkkit/Jobs.h>

#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <set>
#include <thread>
#include <utility>

namespace mkqa::tool {
namespace {

std::vector<std::string> commaList(const std::string& s) {
    std::vector<std::string> out;
    for (size_t at = 0; at <= s.size();) {
        const size_t end = std::min(s.find(',', at), s.size());
        if (end > at) out.push_back(s.substr(at, end - at));
        at = end + 1;
    }
    return out;
}
std::vector<uint32_t> numbers(const std::string& s) {
    std::vector<uint32_t> out;
    for (const double v : numberList(s)) out.push_back(static_cast<uint32_t>(std::max(0.0, v)));
    return out;
}

// "90", "90s", "10m", "2h"
double secondsOf(const std::string& s) {
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    return *end == 'h' ? v * 3600.0 : *end == 'm' ? v * 60.0 : v;
}

bool openProject(const std::string& projectArg, Project& project) {
    std::string directory = projectArg;
    if (directory.empty()) {
        const std::vector<std::string> recent = mkcontract::recentProjects();
        if (!recent.empty()) directory = recent[0];
    }
    if (readProject(directory, project)) return true;
    std::printf("No project (use --project <folder>)\n");
    return false;
}

std::string gameName(const Project& project) { return project.name.empty() ? "MealKitGame" : project.name; }

// The tests run what was built last
void warnOldBuild(const Project& project, const std::string& exe) {
    const std::string changed = newerSource(project, exe);
    if (!changed.empty()) std::printf("warning: the build is older than the code (%s changed): this runs the old game. Build it again\n", changed.c_str());
}

std::vector<Entry> allEntries(const Project& project, const QaSettings& settings) {
    std::vector<Entry> own = listEntries(gameFolder(project.name), project.directory);
    return settings.sharedReports.empty() ? own : mergeEntries(std::move(own), listShared(settings.sharedReports), userAtPc());
}

// A report by its name in the list, or a file from anywhere
bool findReport(const Project& project, const QaSettings& settings, const std::string& name, Report& report) {
    std::vector<Entry> entries = allEntries(project, settings);
    std::erase_if(entries, [&](const Entry& e) { return e.name != name; });
    std::string error;
    if (Entry file; entries.empty() && fileEntry(resolveFile(project, name), file, error)) entries.push_back(file);
    if (entries.empty()) {
        std::printf("No report named %s\n", name.c_str());
        return false;
    }
    loadReport(entries[0], report);
    if (report.error.empty()) return true;
    std::printf("Cannot read %s: %s\n", name.c_str(), report.error.c_str());
    return false;
}

void printChanges(const std::vector<BuildRecord>& builds, size_t index) {
    const std::vector<TestChange> changes = compareBuilds(builds, index);
    bool any = false;
    for (const TestChange& c : changes) {
        if ((c.kind == TestChange::Kind::Same && !c.slower()) || (c.kind == TestChange::Kind::New && builds.size() == 1)) continue;
        any = true;
        std::printf("%-13s %s", c.kind == TestChange::Kind::Same ? "slower" : changeName(c.kind), c.id.c_str());
        const bool bad = c.kind == TestChange::Kind::Broke || c.kind == TestChange::Kind::StillFailing;
        if (bad && !c.since.empty()) std::printf(" (last passed in %s)", c.since.c_str());
        if (c.slower()) std::printf(" (%.1f s, before %.1f s)", c.seconds, c.before);
        if (!c.message.empty()) std::printf(": %s", c.message.c_str());
        std::printf("\n");
    }
    if (!any) std::printf("no change since the build before\n");
}

bool writePage(const std::string& path, const std::string& page) {
    if (mkcontract::writeFile(path, page)) return true;
    std::printf("Cannot write %s\n", path.c_str());
    return false;
}

// "2/4" → 1 of 4 (from 0). false: not such a text
bool parseShard(const std::string& text, size_t& index, size_t& count) {
    char* end = nullptr;
    const unsigned long i = std::strtoul(text.c_str(), &end, 10);
    if (*end != '/') return false;
    const char* rest = end + 1;
    const unsigned long n = std::strtoul(rest, &end, 10);
    if (*end || end == rest || i < 1 || i > n || n > 1000) return false;
    index = i - 1, count = n;
    return true;
}

// Tells the webhook; that it can't doesn't change what the run said
void tellChannel(const Cli& cli, const Project& project, const std::string& text) {
    const char* set = std::getenv("MKQA_NOTIFY");
    const std::string url = !cli.notify.empty() ? cli.notify : set ? set : "";
    std::string error;
    if (!url.empty() && !sendNotice(url, gameName(project) + " (" + userAtPc() + "): " + text, workFolder(project), error)) std::printf("warning: cannot send the notification: %s\n", error.c_str());
}

int runTests(const Cli& cli) {
    if (cli.coverage && cli.memoryCheck) {
        std::printf("--coverage and --memory-check use different builds: one at a time\n");
        return 1;
    }
    // Both run scenarios and random input with their own build, and say nothing about the Release build's times
    const bool special = cli.coverage || cli.memoryCheck;
    const char* config = cli.coverage ? "Coverage" : cli.memoryCheck ? "Sanitize" : "Release";
    Project project;
    if (!openProject(cli.project, project)) return 1;
    const QaSettings settings = readQaSettings(project);
    size_t shard = 0, shards = 1;
    if (!cli.shard.empty() && !parseShard(cli.shard, shard, shards)) {
        std::printf("--shard needs <which>/<of how many>, such as 2/4\n");
        return 1;
    }
    if (cli.build) {
        mkkit::JobProgress p;
        p.what = "Building the game";
        mkkit::reportProgress(p);
        std::printf("building...\n");
        std::fflush(stdout);
        const BuildOutcome built = buildGame(project, buildRoot(project), config, [] { return mkkit::jobStopRequested(); });
        if (!built.ok) {
            std::printf("%s\nthe build %s: no test ran\n", lastLines(built.output, 40).c_str(), built.stopped ? "was stopped" : "failed");
            if (!built.stopped) tellChannel(cli, project, "the build failed, no test ran\n" + lastLines(built.output, 10));
            return 1;
        }
    }
    const std::string headless = cli.coverage ? coverageExe(project) : cli.memoryCheck ? memoryExe(project) : headlessExe(project);
    if (headless.empty()) {
        std::printf("Build the game first: no %s_headless in %s/build/<os>/%s/bin\n", project.name.c_str(), buildRoot(project).c_str(), config);
        return 1;
    }
    if (cli.memoryCheck) memoryCheckEnvironment();
    if (std::string error; cli.coverage && !startCoverage(project, error)) return std::printf("%s\n", error.c_str()), 1;
    std::vector<std::string> tags = cli.tags;
    if (!cli.suite.empty()) {
        const auto it = std::find_if(settings.suites.begin(), settings.suites.end(), [&](const QaSettings::Suite& s) { return s.name == cli.suite; });
        if (it == settings.suites.end()) {
            std::printf("No suite %s in %s\n", cli.suite.c_str(), mkcontract::joinPath(qaFolder(project), "settings.txt").c_str());
            return 1;
        }
        tags.insert(tags.end(), it->tags.begin(), it->tags.end());
    }
    warnOldBuild(project, headless);
    const auto named = [&](const std::string& id) {
        return cli.names.empty() || std::any_of(cli.names.begin(), cli.names.end(), [&](const std::string& n) { return id.find(n) != std::string::npos; });
    };

    RunSettings run;
    run.retries = cli.retry >= 0 ? static_cast<unsigned>(cli.retry) : settings.retries;
    run.repeat = cli.repeat, run.soakSeconds = cli.soak, run.timeoutSeconds = cli.timeout;
    run.memoryCheck = cli.memoryCheck, run.coverage = cli.coverage;
    std::vector<RunTask> tasks;
    std::map<std::string, TestResult> done; // by id
    std::vector<std::string> order;
    size_t found = 0; // tests before they are split between machines
    const auto add = [&](bool ok, RunTask task, const std::string& error) {
        if (found++ % shards != shard) return;
        order.push_back(task.id);
        if (ok) {
            tasks.push_back(std::move(task));
            return;
        }
        TestResult& r = done[task.id];
        r.id = task.id, r.file = task.file, r.state = TestState::Failed, r.failures = {error};
    };
    // Performance and picture tests need a screen and time: they run when somebody asks for them, by an option, a tag or a name
    const auto asked = [&](const char* kind) {
        const auto is = [&](const std::string& s) { return s.rfind(kind, 0) == 0; };
        return std::any_of(tags.begin(), tags.end(), is) || std::any_of(cli.names.begin(), cli.names.end(), is);
    };
    const bool performance = !special && (cli.performance || asked("performance")), pictures = !special && (cli.pictures || asked("picture"));
    const bool saves = !special && (cli.saves || asked("save"));
    const bool screens = !special && (cli.screens || asked("screens"));
    std::vector<std::string> problems;
    if (performance) readPerfTests(project, &problems);
    if (pictures) readShots(project, &problems);
    for (const std::string& p : problems) std::printf("warning: %s\n", p.c_str());
    const std::string folder = cli.results.empty() ? resultsFolder(project, settings) : cli.results;
    const std::vector<BuildRecord> before = performance ? readResults(folder) : std::vector<BuildRecord>();
    RunTask task;
    std::string error;
    for (const TestItem& item : projectTests(project)) {
        if ((item.kind == TestKind::Performance && !performance) || (item.kind == TestKind::Picture && !pictures) || (item.kind == TestKind::Save && !saves) || (item.kind == TestKind::Screens && !screens) || !tagsMatch(item.tags, tags) || !named(item.id)) continue;
        const bool ok = itemTask(project, item, before, run, task, error);
        add(ok, task, error);
    }
    for (unsigned i = 0; i < cli.random; ++i) {
        RandomInput input{cli.seed + i, cli.players, cli.ticks ? cli.ticks : 1800, cli.scene};
        if (!named(randomName(input))) continue;
        const bool ok = randomTask(project, headless, input, run, task, error);
        if (ok && (run.memoryCheck || run.coverage) && !run.timeoutSeconds) task.timeoutSeconds = kScenarioTimeout * 4;
        add(ok, task, error);
    }
    if (cli.mpTest && special) std::printf("warning: --mp-test doesn't run with memory checks or coverage\n");
    else if (cli.mpTest)
        for (const MpCase& c : mpMatrix(cli.ticks, cli.clients, cli.lag, cli.jitter, cli.loss))
            if (named(mpCaseName(c))) add(true, mpTask(project, c, run), {});
    if (order.empty()) {
        if (found) return std::printf("shard %s: none of the %zu tests is for this one\n", cli.shard.c_str(), found), 0;
        std::printf("No tests to run\n");
        return cli.names.empty() && tags.empty() ? 0 : 1; // a name or tag that finds nothing is a typing mistake
    }

    // In the order of the list, each as soon as the ones before it are there
    int failed = 0, flaky = 0, muted = 0;
    std::string broken; // names of the tests that failed, for the notification
    const std::vector<Muted> known = readMuted(project);
    const std::string today = nowText();
    size_t printed = 0;
    std::vector<TestCase> cases;
    std::vector<TestResult> results;
    const auto print = [&] {
        for (; printed < order.size(); ++printed) {
            const auto it = done.find(order[printed]);
            if (it == done.end()) return;
            const TestResult& r = it->second;
            const bool ok = r.state != TestState::Failed;
            const Muted* quiet = ok ? nullptr : mutedTest(known, r.id, today);
            failed += !ok && !quiet, muted += quiet != nullptr, flaky += r.state == TestState::Flaky;
            if (!ok && !quiet) broken += "\n- " + r.id;
            std::printf("%s ", r.state == TestState::Flaky ? "FLAKY" : ok ? "ok  " : quiet ? "MUTED" : "FAIL");
            if (r.file.empty() && r.runs == 1) std::printf("%s %s", r.id.c_str(), ok ? mpTestResult(r.output, 0, 0, 0).line.c_str() : "");
            else if (r.file.empty()) std::printf("%s", r.id.c_str());
            else if (!r.perf.values.empty()) {
                std::printf("%s", r.id.c_str());
                for (const auto& [key, value] : r.perf.values)
                    if (const PerfMetric* m = perfMetric(key)) std::printf(" %s=%.*f", m->key, m->digits, value);
            } else if (r.checks == 0) std::printf("%s", r.id.c_str());
            else if (r.id == mkcontract::utf8Of(mkcontract::pathOf(r.file).stem())) std::printf("%s checks=%u", r.file.c_str(), r.checks);
            else std::printf("%s checks=%u", r.id.c_str(), r.checks);
            if (r.runs > 1) std::printf(" runs=%u failed=%u", r.runs, r.failedRuns);
            std::printf("\n");
            if (quiet) std::printf("     muted %s%s%s\n", quiet->until.empty() ? "for good" : ("until " + quiet->until).c_str(), quiet->why.empty() ? "" : ": ", quiet->why.c_str());
            for (const std::string& line : r.failures) std::printf("     %s\n", line.c_str());
            for (const HitchSystem& s : r.perf.blamed) std::printf("     hitches: %s\n", hitchText(s).c_str());
            if (!ok && r.id.rfind("random ", 0) == 0) std::printf("     to run it again: %s\n", r.file.c_str());
            std::fflush(stdout);
            cases.push_back(testCase(r));
            if (quiet) cases.back().skipped = true, cases.back().message = "muted: " + quiet->why + "\n" + cases.back().message;
            results.push_back(r);
        }
    };
    // As another program's job (mkkit/Jobs.h; MealKit-MCP) it says how far it is, and ends what it started when it is asked to stop
    size_t told = std::string::npos;
    bool stopped = false;
    const auto tell = [&] {
        if (told == done.size()) return;
        told = done.size();
        mkkit::JobProgress p;
        p.fraction = static_cast<float>(told) / static_cast<float>(order.size());
        p.what = std::to_string(told) + " of " + std::to_string(order.size()) + " tests";
        mkkit::reportProgress(p);
    };
    Runner runner;
    runner.add(std::move(tasks), cli.jobs >= 0 ? static_cast<unsigned>(cli.jobs) : settings.jobs);
    for (;;) {
        const bool last = runner.left() == 0;
        for (TestResult& r : runner.take())
            if (r.ended()) done[r.id] = std::move(r);
        print();
        tell();
        if (last) break;
        if (!stopped && mkkit::jobStopRequested()) {
            stopped = true;
            runner.stop();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    if (stopped) { // half a run says nothing about the build
        std::printf("stopped: %zu of %zu tests ran\n", done.size(), order.size());
        return 1;
    }
    std::printf("%zu passed, %d flaky, %d failed", results.size() - static_cast<size_t>(failed + flaky + muted), flaky, failed);
    if (muted) std::printf(", %d muted", muted);
    std::printf("\n");
    if (failed) tellChannel(cli, project, std::to_string(failed) + " of " + std::to_string(results.size()) + " tests failed" + broken);

    int code = failed || (flaky && cli.failOnFlaky) ? 1 : 0;
    if (!cli.junit.empty() && !writePage(cli.junit, junitXml(gameName(project), cases))) code = 1;
    if (cli.coverage) {
        Coverage coverage;
        std::string why;
        if (finishCoverage(project, headless, coverage, why)) std::printf("\n%sreport: %s\n", coverageText(coverage).c_str(), mkcontract::joinPath(mkcontract::joinPath(coverageFolder(project), "html"), "index.html").c_str());
        else std::printf("no coverage: %s\n", why.c_str()), code = 1;
    }
    const bool noResults = cli.noResults || special;
    if (noResults && cli.html.empty()) return code;
    std::string build;
    for (const TestResult& r : results)
        if (build.empty()) build = r.build;
    if (build.empty()) build = askBuild(headless); // only mp_test ran: its games write to files
    const BuildRecord mine = buildOf(build, headless);
    const bool ownFolder = !cli.results.empty() || !settings.results.empty();
    if (!noResults && !keepResults(folder, mine, results, ownFolder ? 0 : kKeptBuilds, error)) {
        std::printf("Cannot keep the results: %s\n", error.c_str());
        code = 1;
    }
    const std::vector<BuildRecord> builds = readResults(folder);
    for (size_t i = 0; i < builds.size() && !noResults; ++i)
        if (builds[i].id == mine.id && builds[i].commit == mine.commit && builds[i].version == mine.version && builds[i].system == mine.system && builds.size() > 1) {
            std::printf("\nbuild %s:\n", builds[i].label().c_str());
            printChanges(builds, i);
        }
    if (!cli.html.empty() && !writePage(cli.html, htmlReport(gameName(project), builds, readPerfTests(project)))) code = 1;
    std::fflush(stdout);
    return code;
}

int printHistory(const Cli& cli) {
    Project project;
    if (cli.results.empty() && !openProject(cli.project, project)) return 1;
    if (!cli.results.empty() && !cli.project.empty()) readProject(cli.project, project);
    const std::vector<BuildRecord> builds = readResults(cli.results.empty() ? resultsFolder(project, readQaSettings(project)) : cli.results);
    for (const BuildRecord& b : builds) {
        const auto count = [&](TestState s) { return static_cast<int>(std::count_if(b.tests.begin(), b.tests.end(), [&](const TestRecord& t) { return t.state == s; })); };
        std::printf("%s  %s  %s  %d passed, %d flaky, %d failed\n", b.last.c_str(), b.label().c_str(), b.system.c_str(), count(TestState::Passed), count(TestState::Flaky), count(TestState::Failed));
    }
    if (builds.empty()) std::printf("No test results yet\n");
    else {
        std::printf("\nbuild %s:\n", builds.back().label().c_str());
        printChanges(builds, builds.size() - 1);
    }
    return cli.html.empty() || writePage(cli.html, htmlReport(gameName(project), builds, readPerfTests(project))) ? 0 : 1;
}

// --balance: many bot matches, added up
int balanceRun(const Cli& cli) {
    Project project;
    if (!openProject(cli.project, project)) return 1;
    if (cli.build) {
        std::printf("building...\n");
        std::fflush(stdout);
        const BuildOutcome built = buildGame(project, buildRoot(project), "Release", [] { return mkkit::jobStopRequested(); });
        if (!built.ok) {
            std::printf("%s\nthe build %s: no match ran\n", lastLines(built.output, 40).c_str(), built.stopped ? "was stopped" : "failed");
            if (!built.stopped) tellChannel(cli, project, "the build failed, no balance match ran\n" + lastLines(built.output, 10));
            return 1;
        }
    }
    const std::string headless = headlessExe(project);
    if (headless.empty()) {
        std::printf("Build the game first (or --build): no %s_headless in %s/build/<os>/Release/bin\n", project.name.c_str(), buildRoot(project).c_str());
        return 1;
    }
    BalanceSettings settings;
    settings.matches = cli.balance;
    if (cli.playersGiven) settings.players = std::clamp(cli.players, 1u, 8u);
    if (!cli.length.empty()) settings.seconds = secondsOf(cli.length);
    if (!(settings.seconds > 0.0)) return std::printf("--length %s: a time such as 180 or 3m\n", cli.length.c_str()), 1;
    settings.seed = cli.seedGiven ? cli.seed : 1;
    if (!cli.scene.empty()) {
        settings.scene = resolveFile(project, cli.scene);
        if (settings.scene.empty() || !mkcontract::pathExists(settings.scene)) return std::printf("No scene %s\n", cli.scene.c_str()), 1;
    }
    if (!cli.tuning.empty()) {
        settings.tuning = resolveFile(project, cli.tuning);
        if (settings.tuning.empty() || !mkcontract::pathExists(settings.tuning)) return std::printf("No tuning file %s\n", cli.tuning.c_str()), 1;
    }
    if (cli.jobs >= 0) settings.jobs = static_cast<unsigned>(cli.jobs);
    if (cli.timeout) settings.timeoutSeconds = cli.timeout;
    warnOldBuild(project, headless);
    size_t printed = 0;
    const BalanceResult result = runBalance(project, headless, settings, [] { return mkkit::jobStopRequested(); }, [&](size_t done, size_t of) {
        mkkit::JobProgress p;
        p.fraction = static_cast<float>(done) / static_cast<float>(of);
        p.what = std::to_string(done) + " of " + std::to_string(of) + " matches";
        mkkit::reportProgress(p);
        if (done * 10 / of > printed * 10 / of) std::printf("%s\n", p.what.c_str()), std::fflush(stdout);
        printed = done;
    });
    if (result.stopped) return std::printf("stopped\n"), 1;
    if (!result.totals[0].matches) {
        std::printf("No match ran. The game needs module game 0.2.119 or newer. The first one said:\n%s\n", result.error.c_str());
        tellChannel(cli, project, "no balance match ran\n" + result.error);
        return 1;
    }
    std::printf("\n%s", balanceText(project, settings, result).c_str());
    if (result.failed) std::printf("\n%u matches failed, the first:\n%s\n", result.failed, result.error.c_str());
    std::string page = cli.html;
    if (page.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(mkcontract::pathOf(workFolder(project)), ec);
        page = mkcontract::joinPath(workFolder(project), "balance.html");
    }
    if (!writePage(page, balanceHtml(gameName(project), project, settings, result))) return 1;
    std::printf("\nreport: %s\n", page.c_str());
    if (result.failed) tellChannel(cli, project, std::to_string(result.failed) + " balance matches failed");
    std::fflush(stdout);
    return result.failed ? 1 : 0;
}

// --bisect: the commit that broke a test
int findChange(const Cli& cli) {
    BisectRequest request;
    if (!openProject(cli.project, request.project)) return 1;
    request.test = cli.bisect, request.bad = cli.bad, request.good = cli.good, request.engine = cli.engineCommits;
    if (request.good.empty() && !request.engine) { // the history knows the game's commits only
        const std::string folder = cli.results.empty() ? resultsFolder(request.project, readQaSettings(request.project)) : cli.results;
        request.good = lastPassedCommit(readResults(folder), request.test);
        request.remembered = true;
    }
    size_t steps = 0;
    const BisectResult r = findBreakingChange(
        request,
        [&](const std::string& line) {
            std::printf("%s\n", line.c_str());
            std::fflush(stdout);
            mkkit::JobProgress p;
            p.what = "Step " + std::to_string(++steps);
            mkkit::reportProgress(p);
        },
        [] { return mkkit::jobStopRequested(); });
    if (!r.found) return std::printf("not found: %s\n", r.error.c_str()), 1;
    if (r.commits.size() == 1) std::printf("BROKE %s\n", r.commits[0].c_str());
    else {
        std::printf("BROKE one of these (the ones before the last don't build):\n");
        for (const std::string& c : r.commits) std::printf("BROKE %s\n", c.c_str());
    }
    return 0;
}

// --health: how the versions of the game do
int printHealth(const Cli& cli) {
    Project project;
    if (!openProject(cli.project, project)) return 1;
    const QaSettings settings = readQaSettings(project);
    const SymbolSource symbols = symbolSource(buildRoot(project), settings.symbols);
    std::vector<Report> reports;
    for (const Entry& e : allEntries(project, settings)) {
        loadReport(e, reports.emplace_back());
        resolveCrash(reports.back(), symbols);
    }
    const std::vector<VersionHealth> versions = versionHealth(reports);
    std::printf("%s", versions.empty() ? "No reports yet\n" : healthText(versions, reports).c_str());
    return 0;
}

// --mute, --unmute: qa/muted.txt
int setMuted(const Cli& cli) {
    Project project;
    if (!openProject(cli.project, project)) return 1;
    const bool mute = !cli.mute.empty();
    const std::string test = mute ? cli.mute : cli.unmute;
    const std::vector<TestItem> items = projectTests(project);
    if (mute && std::none_of(items.begin(), items.end(), [&](const TestItem& i) { return i.id == test; }) && test.rfind("mp_test", 0) != 0 && test.rfind("random ", 0) != 0)
        return std::printf("No test named %s\n", test.c_str()), 1;
    std::string until = cli.until.empty() ? dateAfter(nowText(), 14) : cli.until == "always" ? std::string() : cli.until;
    std::string error;
    if (mute && !(muteTest(project, {test, until, cli.why}, error))) return std::printf("%s\n", error.c_str()), 1;
    if (mute && mutedTest(readMuted(project), test, nowText()) == nullptr) return std::printf("--until %s: a date from today on (2027-01-31), or always\n", cli.until.c_str()), 1;
    if (!mute && !unmuteTest(project, test, error)) return std::printf("%s\n", error.c_str()), 1;
    std::printf("%s %s%s\n", mute ? "muted" : "unmuted", test.c_str(), !mute ? "" : until.empty() ? " for good" : (" until " + until).c_str());
    return 0;
}

int makeScenario(const Cli& cli) {
    Project project;
    Report report;
    if (!openProject(cli.project, project) || !findReport(project, readQaSettings(project), cli.makeScenario, report)) return 1;
    const std::string headless = headlessExe(project);
    std::string path, error;
    if (headless.empty()) error = "the game's headless executable isn't built";
    else if (writeScenarioFromReport(report, project, path, error)) {
        warnOldBuild(project, headless);
        mkkit::RunOptions options;
        options.stop = mkkit::StopMode::Kill;
        options.timeoutSeconds = cli.timeout ? cli.timeout : kScenarioTimeout;
        const mkkit::RunResult run = mkkit::runProgram(scenarioArgs(headless, path, true), options);
        const ScenarioResult r = scenarioResult(run.output, run.exitCode, 0.0, run.timedOut ? options.timeoutSeconds : 0);
        const bool ok = r.state == ScenarioResult::State::Passed;
        std::printf("%s %s checks=%u\n", ok ? "saved" : "FAIL", path.c_str(), r.checks);
        return ok ? 0 : 1;
    }
    std::printf("Cannot save the scenario: %s\n", error.c_str());
    return 1;
}

// --approve, --accept-performance: what the last run gave is what the next ones are compared with
int takeAsRight(const Cli& cli) {
    Project project;
    if (!openProject(cli.project, project)) return 1;
    const std::string results = cli.results.empty() ? resultsFolder(project, readQaSettings(project)) : cli.results;
    int code = 0;
    const std::vector<TestItem> items = projectTests(project);
    const auto take = [&](TestKind kind, const std::vector<std::string>& names, const char* prefix) {
        std::string error;
        for (const std::string& name : names) {
            bool found = false;
            for (const TestItem& i : items) {
                const bool all = name == "all" && (kind == TestKind::Performance || mkcontract::pathExists(shotPicture(project, i.id)));
                if (i.kind != kind || !(all || i.id == name || (i.name == name && i.backend.empty()))) continue;
                found = true;
                const bool ok = kind == TestKind::Picture ? approvePicture(project, i.id, i.name, error) : acceptPerf(results, i.id, error);
                if (ok) std::printf("%s %s\n", kind == TestKind::Picture ? "approved" : "accepted", (kind == TestKind::Picture ? approvedPicture(project, i.name) : i.id).c_str());
                else std::printf("Cannot take %s: %s\n", i.id.c_str(), error.c_str()), code = 1;
            }
            if (!found) std::printf("No %s test %s\n", prefix, name.c_str()), code = 1;
        }
    };
    take(TestKind::Picture, cli.approve, "picture");
    take(TestKind::Performance, cli.accept, "performance");
    return code;
}

// --show --files: what is in the report, as files a program can look at
int writeParts(const Report& report, const std::string& folder) {
    std::vector<ZipEntry> parts;
    std::string error;
    bool repacked = false;
    if (report.entry.kind == Kind::Desync) {
        for (const std::string& part : report.entry.parts) {
            std::string text;
            const std::string path = mkcontract::joinPath(folder, mkcontract::utf8Of(mkcontract::pathOf(part).filename()));
            if (!mkcontract::readFile(part, text) || !writePage(path, text)) return 1;
            std::printf("wrote: %s\n", path.c_str());
        }
        return 0;
    }
    if (report.entry.kind != Kind::Replay && !readReportFiles(report.entry.path, parts, repacked, error)) {
        std::printf("Cannot read %s: %s\n", report.entry.name.c_str(), error.c_str());
        return 1;
    }
    for (const ZipEntry& part : parts) {
        if (part.name != "screenshot.png" && part.name != "log.txt" && part.name != "replay.rec") continue;
        const std::string path = mkcontract::joinPath(folder, part.name);
        if (!writePage(path, std::string(part.data.begin(), part.data.end()))) return 1;
        std::printf("wrote: %s\n", path.c_str());
    }
    return 0;
}

// --open: Open in Editor. The editor goes on after this program, without its output: a script that reads that would wait for the editor
int openReport(const Cli& cli) {
    Project project;
    Report report;
    if (!openProject(cli.project, project) || !findReport(project, readQaSettings(project), cli.open, report)) return 1;
    std::string file, error;
    const std::string editor = editorExe(project.engine);
    uint32_t tick = 0;
    if (!cli.tick.empty()) {
        if (!isTime(cli.tick)) return std::printf("--tick %s: a tick (300) or a time (2.5s)\n", cli.tick.c_str()), 1;
        tick = std::max(1u, tickOf(cli.tick, project.tickRate));
    }
    if (report.entry.kind == Kind::Desync) { // the recording of that match
        if (!tick) tick = static_cast<uint32_t>(std::strtoul(report.value("tick").c_str(), nullptr, 10));
        std::vector<Report> all;
        for (const Entry& e : allEntries(project, readQaSettings(project)))
            if (e.kind != Kind::Desync) loadReport(e, all.emplace_back());
        const size_t found = recordingOf(all, report);
        if (found != std::string::npos) report = std::move(all[found]);
    }
    if (tick && !opensAtTick(project)) error = "opening at a tick needs engine 0.9.75 or newer";
    else if (report.entry.kind == Kind::Desync) error = "there is no recording of that match";
    else if (tick && report.recording.valid && tick > report.recording.ticks) error = "the recording has only " + std::to_string(report.recording.ticks) + " ticks";
    else if (!report.recording.valid) error = "it has no input recording (made outside a match)";
    else if (editor.empty()) error = "the editor isn't built in " + project.engine;
    else if (editorFile(report, file, error)) {
        const std::vector<std::string> args = editorReplayArgs(editor, project, file, tick);
        std::vector<const char*> argv;
        for (const std::string& a : args) argv.push_back(a.c_str());
        argv.push_back(nullptr);
        const SDL_PropertiesID how = SDL_CreateProperties();
        SDL_SetPointerProperty(how, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, argv.data());
        SDL_SetBooleanProperty(how, SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN, true);
        SDL_Process* process = SDL_CreateProcessWithProperties(how);
        if (!process) error = SDL_GetError();
        SDL_DestroyProperties(how);
        SDL_DestroyProcess(process);
    }
    if (error.empty()) std::printf("opened %s in %s\n", report.entry.name.c_str(), editor.c_str());
    else std::printf("Cannot open %s: %s\n", report.entry.name.c_str(), error.c_str());
    return error.empty() ? 0 : 1;
}

// --fields: what a check can name, with the values at a tick
int printFields(const Cli& cli) {
    Project project;
    if (!openProject(cli.project, project)) return 1;
    const std::string headless = headlessExe(project);
    if (headless.empty()) {
        std::printf("Build the game first: no %s_headless in %s/build/<os>/Release/bin\n", project.name.c_str(), buildRoot(project).c_str());
        return 1;
    }
    std::string text, folder = mkcontract::joinPath(project.directory, "tests");
    if (!cli.file.empty()) {
        const std::string file = resolveFile(project, cli.file);
        if (file.empty() || !mkcontract::readFile(file, text)) {
            std::printf("Cannot read %s\n", cli.file.c_str());
            return 1;
        }
        folder = mkcontract::utf8Of(mkcontract::pathOf(file).parent_path());
    }
    ScenarioDoc doc = ScenarioDoc::parse(text);
    if (!cli.scene.empty()) doc.setValue("scene", cli.scene);
    if (cli.seedGiven) doc.setValue("seed", std::to_string(cli.seed));
    const ScenarioCheck at{cli.tick.empty() ? "1" : cli.tick, "tick", "==", "0"};
    if (const std::string problem = checkProblem(at); !problem.empty()) {
        std::printf("--tick %s: %s\n", cli.tick.c_str(), problem.c_str());
        return 1;
    }
    const double when = std::strtod(at.when.c_str(), nullptr);
    const uint32_t tick = static_cast<uint32_t>(at.when.back() == 's' ? std::round(when * project.tickRate) : when);
    warnOldBuild(project, headless);
    const StateFields fields = readStateFields(project, headless, doc, folder, tick);
    if (fields.list.empty()) {
        std::printf("Cannot read the fields: %s\n", fields.error.c_str());
        return 1;
    }
    std::printf("FIELDS tick %u, %s\n", tick, doc.value("inputs").empty() ? "the solo bot plays" : ("recording " + doc.value("inputs")).c_str());
    for (const auto& [path, value] : fields.list) std::printf("%s = %s\n", path.c_str(), value.c_str());
    return 0;
}

int writeScenario(const Cli& cli) {
    Project project;
    if (!openProject(cli.project, project)) return 1;
    mkcontract::WriteJob job = cli.write;
    job.project = project.directory;
    return mkcontract::runWrite(job, {{".scenario"}, [&](const std::string& text) { return writeFindings(project, job.file, text); }, "tests"});
}

int printCheck(const Cli& cli) {
    Project project;
    if (!openProject(cli.project, project)) return 1;
    const ProjectCheck check = checkProject(project, cli.toolPaths);
    std::printf("%s", checkText(check, cli.checkAll).c_str());
    return check.passed() ? 0 : 1;
}

int showReport(const Cli& cli, bool issue) {
    Project project;
    Report report;
    if (!openProject(cli.project, project)) return 1;
    const QaSettings settings = readQaSettings(project);
    if (!findReport(project, settings, issue ? cli.issue : cli.show, report)) return 1;
    resolveCrash(report, symbolSource(buildRoot(project), settings.symbols));
    if (!issue) {
        std::printf("%s", report.summaryText().c_str());
        if (!report.stackProblem.empty()) std::printf("note: %s\n", report.stackProblem.c_str());
        const Triage t = readTriage(report.entry);
        if (t.touched()) std::printf("status: %s%s%s\n", statusName(t.status), t.fixedIn.empty() ? "" : " in ", t.fixedIn.c_str());
        if (!t.owner.empty()) std::printf("owner: %s\n", t.owner.c_str());
        if (!t.issue.empty()) std::printf("issue: %s\n", t.issue.c_str());
        if (!t.note.empty()) std::printf("note: %s\n", t.note.c_str());
        for (const std::string& f : attachedFiles(report.entry)) std::printf("file: %s\n", f.c_str());
        return cli.files.empty() ? 0 : writeParts(report, cli.files);
    }
    const std::string title = issueTitle(report), body = issueBody(report);
    std::printf("%s\n\n%s\n", title.c_str(), body.c_str());
    if (!settings.github.empty()) std::printf("\n%s\n", newIssueUrl(settings.github, title, body).c_str());
    return 0;
}

// --list: the reports of this PC and of the shared folder, or only --file
int printList(const Cli& cli) {
    Project project;
    if (!openProject(cli.project, project)) return 1;
    const QaSettings settings = readQaSettings(project);
    std::printf("game: %s %s\n", project.name.c_str(), gameFolder(project.name).c_str());
    std::vector<Report> reports;
    std::vector<Entry> entries;
    if (cli.file.empty()) {
        entries = allEntries(project, settings);
    } else {
        std::string error;
        if (!fileEntry(resolveFile(project, cli.file), entries.emplace_back(), error)) {
            std::printf("Cannot open %s: %s\n", cli.file.c_str(), error.c_str());
            return 1;
        }
    }
    const SymbolSource symbols = symbolSource(buildRoot(project), settings.symbols);
    std::vector<Triage> triage;
    for (const Entry& e : entries) {
        loadReport(e, reports.emplace_back());
        resolveCrash(reports.back(), symbols);
        triage.push_back(readTriage(e));
    }
    for (size_t i = 0; i < reports.size(); ++i) {
        const Report& r = reports[i];
        const Entry& e = r.entry;
        std::printf("%s %s", kindName(e.kind), e.name.c_str());
        if (!e.from.empty()) std::printf(" from %s", e.from.c_str());
        if (!r.error.empty()) std::printf(" error: %s", r.error.c_str());
        if (r.recording.valid) std::printf(" players %u ticks %u", r.recording.players, r.recording.ticks);
        if (!r.value("tick").empty()) std::printf(" tick %s", r.value("tick").c_str());
        if (!r.value("note").empty()) std::printf(" note \"%s\"", r.value("note").c_str());
        if (!r.desyncSite.empty()) std::printf(" differs \"%s\"", r.desyncSite.c_str());
        if (!r.crashSite.empty()) std::printf(" crash \"%s\" same %zu", r.crashSite.c_str(), sameCrash(reports, i).size());
        const GroupTriage group = groupTriage(reports, triage, i);
        const Triage& t = triage[group.from];
        if (t.touched()) std::printf(" status %s", group.cameBack ? "came-back" : statusName(t.status));
        if (!t.owner.empty()) std::printf(" owner %s", t.owner.c_str());
        std::printf("\n");
    }
    std::fflush(stdout);
    return 0;
}

// The crontab, or false when it can't be read: writing over one that wasn't read would lose its lines
bool readCrontab(std::string& out) {
    mkkit::RunOptions options;
    options.timeoutSeconds = 30;
    const mkkit::RunResult r = mkkit::runProgram({"crontab", "-l"}, options);
    if (r.exitCode == 0) return out = r.output, true;
    out.clear();
    return r.output.find("no crontab") != std::string::npos;
}

int setSchedule(const Cli& cli) {
#if defined(_WIN32)
    constexpr bool windows = true;
#else
    constexpr bool windows = false;
#endif
    unsigned hour = 0, minute = 0;
    if (!cli.unschedule && !scheduleTime(cli.schedule, hour, minute)) {
        std::printf("--schedule needs a time such as 03:00\n");
        return 1;
    }
    Project project;
    if (!openProject(cli.project, project)) return 1;
    const std::string name = scheduleName(project.directory);
    const std::string script = mkcontract::joinPath(cli.userDir, "schedule-" + name.substr(name.size() - 8) + (windows ? ".cmd" : ".sh"));
    if (!cli.unschedule) {
        const char* base = SDL_GetBasePath();
        std::vector<std::string> command = {mkcontract::joinPath(base ? base : "", windows ? "MkQA.exe" : "MkQA"), "--project", project.directory};
        bool runs = false, html = false;
        for (size_t i = 0; i < cli.kept.size(); ++i) {
            if (cli.kept[i] == "--project") ++i;
            else runs = runs || cli.kept[i] == "--run-tests" || cli.kept[i] == "--balance", html = html || cli.kept[i] == "--html", command.push_back(cli.kept[i]);
        }
        if (!runs) command.push_back("--run-tests");
        if (!html) command.insert(command.end(), {"--html", mkcontract::joinPath(workFolder(project), cli.balance ? "balance.html" : "scheduled.html")});
        std::error_code ec;
        std::filesystem::create_directories(mkcontract::pathOf(workFolder(project)), ec);
        if (!mkcontract::writeFile(script, scheduleScript(command, windows))) {
            std::printf("cannot write %s\n", script.c_str());
            return 1;
        }
    }
    mkkit::RunOptions options;
    options.timeoutSeconds = 30;
    mkkit::RunResult r;
    if (windows) {
        std::vector<std::string> args = {"schtasks", cli.unschedule ? "/Delete" : "/Create", "/F", "/TN", name};
        if (!cli.unschedule) args.insert(args.end(), {"/SC", "DAILY", "/ST", cli.schedule, "/TR", "\"" + script + "\""});
        r = mkkit::runProgram(args, options);
    } else {
        std::string crontab;
        if (!readCrontab(crontab)) {
            std::printf("cannot read the crontab (is cron installed?): nothing was changed\n");
            return 1;
        }
        const std::string next = crontabWith(crontab, name, cli.unschedule ? std::string() : cronLine(name, hour, minute, script));
        const std::string file = script + ".crontab";
        if (!mkcontract::writeFile(file, next)) {
            std::printf("cannot write %s\n", file.c_str());
            return 1;
        }
        r = mkkit::runProgram({"crontab", file}, options);
        std::error_code ec;
        std::filesystem::remove(mkcontract::pathOf(file), ec);
    }
    if (r.exitCode != 0) {
        std::printf("the system's scheduler refused: %s\n", r.output.c_str());
        return 1;
    }
    if (cli.unschedule) {
        std::error_code ec;
        std::filesystem::remove(mkcontract::pathOf(script), ec);
        std::printf("%s: no longer scheduled\n", name.c_str());
    } else
        std::printf("%s: every day at %s (%s)\n", name.c_str(), cli.schedule.c_str(), script.c_str());
    return 0;
}

} // namespace

bool Cli::take(int& i, int argc, char** argv) {
    const std::string first = argv[i];
    if (first == "--unschedule") return unschedule = true;
    if (first == "--schedule" && i + 1 < argc) return schedule = argv[++i], true;
    const int from = i;
    if (!takeOne(i, argc, argv)) return false;
    kept.insert(kept.end(), argv + from, argv + i + 1);
    return true;
}

bool Cli::takeOne(int& i, int argc, char** argv) {
    const std::string a = argv[i];
    const auto flag = [&](const char* name, bool& out) { return a == name ? (out = true) : false; };
    if (flag("--list", list) || flag("--run-tests", runTests) || flag("--history", history) || flag("--mp-test", mpTest) || flag("--fail-on-flaky", failOnFlaky) ||
        flag("--no-results", noResults) || flag("--fields", fields) || flag("--performance", performance) || flag("--pictures", pictures) || flag("--saves", saves) || flag("--screens", screens) ||
        flag("--check", check) || flag("--memory-check", memoryCheck) || flag("--coverage", coverage) || flag("--build", build) || flag("--health", health) || flag("--engine", engineCommits) || (a == "--check-all" && (check = checkAll = true)) || write.take(i, argc, argv))
        return true;
    if (i + 1 >= argc) return false;
    const std::string v = argv[i + 1];
    const auto number = [&] { return static_cast<unsigned>(std::strtoul(v.c_str(), nullptr, 10)); };
    const auto append = [&](std::vector<std::string>& to) {
        for (std::string& s : commaList(v)) to.push_back(std::move(s));
    };
    if (a == "--project") project = v;
    else if (a == "--file") file = v;
    else if (a == "--bisect") bisect = v;
    else if (a == "--good") good = v;
    else if (a == "--bad") bad = v;
    else if (a == "--shard") shard = v;
    else if (a == "--notify") notify = v;
    else if (a == "--mute") mute = v;
    else if (a == "--unmute") unmute = v;
    else if (a == "--until") until = v;
    else if (a == "--why") why = v;
    else if (a == "--show") show = v;
    else if (a == "--tool-path") toolPaths.push_back(v);
    else if (a == "--files") files = v;
    else if (a == "--open") open = v;
    else if (a == "--tick") tick = v;
    else if (a == "--issue") issue = v;
    else if (a == "--make-scenario") makeScenario = v;
    else if (a == "--junit") junit = v;
    else if (a == "--html") html = v;
    else if (a == "--results") results = v;
    else if (a == "--timeout") timeout = number();
    else if (a == "--test") append(names);
    else if (a == "--tag") append(tags);
    else if (a == "--approve") append(approve);
    else if (a == "--accept-performance") append(accept);
    else if (a == "--suite") suite = v;
    else if (a == "--jobs") jobs = static_cast<int>(number());
    else if (a == "--retry") retry = static_cast<int>(number());
    else if (a == "--repeat") repeat = std::max(1u, number());
    else if (a == "--soak") soak = secondsOf(v);
    else if (a == "--random") random = number();
    else if (a == "--seed") seed = std::strtoull(v.c_str(), nullptr, 10), seedGiven = true;
    else if (a == "--players") players = number(), playersGiven = true;
    else if (a == "--balance") balance = number();
    else if (a == "--length") length = v;
    else if (a == "--tuning") tuning = v;
    else if (a == "--ticks") ticks = number();
    else if (a == "--scene") scene = v;
    else if (a == "--clients") clients = numbers(v);
    else if (a == "--lag") lag = numbers(v);
    else if (a == "--jitter") jitter = numbers(v);
    else if (a == "--loss") loss = numberList(v);
    else return false;
    ++i;
    return true;
}

int Cli::run() {
    if (!schedule.empty() || unschedule) return setSchedule(*this);
    if (write.asked()) return writeScenario(*this);
    if (project.empty() && !file.empty()) project = projectAbove(file);
    if (check) return printCheck(*this);
    if (fields) return printFields(*this);
    if (!bisect.empty()) return findChange(*this);
    if (health) return printHealth(*this);
    if (!mute.empty() || !unmute.empty()) return setMuted(*this);
    if (!open.empty()) return openReport(*this);
    if (list) return printList(*this);
    if (!approve.empty() || !accept.empty()) return takeAsRight(*this);
    if (balance) return balanceRun(*this);
    if (runTests) return mkqa::tool::runTests(*this);
    if (history) return printHistory(*this);
    if (!show.empty()) return showReport(*this, false);
    if (!issue.empty()) return showReport(*this, true);
    return mkqa::tool::makeScenario(*this);
}

} // namespace mkqa::tool
