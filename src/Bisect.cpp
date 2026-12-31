#include "mkqa/Bisect.h"

#include "mkqa/Build.h"
#include "mkqa/Runner.h"
#include "mkqa/Tests.h"

#include <mkcontract/Files.h>
#include <mkcontract/Text.h>

#include <mkkit/Jobs.h>

#include <algorithm>
#include <filesystem>
#include <map>
#include <system_error>

namespace fs = std::filesystem;

namespace mkqa {

BisectRange bisect(size_t commits, const std::function<Verdict(size_t)>& test, const std::function<bool()>& stopped) {
    BisectRange r;
    if (commits == 0) return r;
    // good: index + 1 of the newest commit known good (0: the one before the first); bad: the oldest known bad
    size_t good = 0, bad = commits - 1;
    std::vector<bool> skipped(commits, false);
    while (good < bad) {
        if (stopped && stopped()) {
            r.stopped = true;
            break;
        }
        // The one in the middle of [good, bad), or the nearest to it that can be told
        const size_t middle = good + (bad - good) / 2;
        size_t at = commits;
        for (size_t d = 0; d < bad - good && at == commits; ++d) {
            if (middle + d < bad && !skipped[middle + d]) at = middle + d;
            else if (middle >= good + d && !skipped[middle - d]) at = middle - d;
        }
        if (at == commits) break; // none of them can
        switch (test(at)) {
        case Verdict::Good: good = at + 1; break;
        case Verdict::Bad: bad = at; break;
        case Verdict::Skip: skipped[at] = true; break;
        }
    }
    r.first = good, r.last = bad;
    return r;
}

std::string lastPassedCommit(const std::vector<BuildRecord>& builds, const std::string& id) {
    for (auto b = builds.rbegin(); b != builds.rend(); ++b) {
        const TestRecord* t = b->find(id);
        if (!t || t->state != TestState::Passed) continue;
        std::string commit = b->commit;
        // "c6ea04d+": built with files that weren't committed, so the commit alone may not have passed
        if (commit.empty() || commit == "local" || commit.back() == '+') continue;
        return commit;
    }
    return {};
}

namespace {

struct Git {
    std::string folder;
    bool run(std::initializer_list<std::string> args, std::string& out) const {
        std::vector<std::string> all = {"git", "-C", folder};
        all.insert(all.end(), args.begin(), args.end());
        mkkit::RunOptions options;
        options.stop = mkkit::StopMode::Kill;
        options.timeoutSeconds = 600;
        const mkkit::RunResult r = mkkit::runProgram(all, options);
        out = mkcontract::trim(r.output);
        return r.exitCode == 0;
    }
};

// tests/ as it is now over the old commit's
bool copyTests(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    fs::remove_all(to, ec);
    ec.clear();
    fs::copy(from, to, fs::copy_options::recursive, ec);
    return !ec;
}

} // namespace

BisectResult findBreakingChange(const BisectRequest& request, const std::function<void(const std::string&)>& log, const std::function<bool()>& stopped) {
    BisectResult out;
    const auto fail = [&](const std::string& why) {
        out.error = why;
        return out;
    };
    const Project& project = request.project;
    if (buildRoot(project) != project.directory) return fail("this works for a game with its own build.bat, not for a sample built with the engine");
    TestItem item;
    bool there = false;
    for (const TestItem& i : projectTests(project))
        if (i.id == request.test) item = i, there = true;
    if (!there) return fail("no test named " + request.test);
    if (item.kind == TestKind::Performance) return fail("a performance test is compared with earlier numbers, which this search can't do");

    const Git own{project.directory};
    std::string top, prefix, good, bad, text;
    if (!own.run({"rev-parse", "--show-toplevel"}, top) || !own.run({"rev-parse", "--show-prefix"}, prefix)) return fail("the project isn't in a git repository (or git isn't installed)");
    const bool given = !request.good.empty() && !request.remembered;
    if (!request.good.empty() && !own.run({"rev-parse", "--verify", request.good + "^{commit}"}, good)) {
        if (given) return fail("no commit " + request.good);
        good.clear(); // the history names a commit that was rewritten or that this clone doesn't have
    }
    const std::string wanted = request.bad.empty() ? "HEAD" : request.bad;
    if (!own.run({"rev-parse", "--verify", wanted + "^{commit}"}, bad)) return fail("no commit " + wanted);
    if (!good.empty()) {
        const bool before = good != bad && own.run({"merge-base", "--is-ancestor", good, bad}, text);
        if (!before && given) return fail("the good commit isn't before the bad one");
        if (!before) good.clear();
    }
    // Where to look for a commit that passes when none is known, newest first
    if (!own.run({"rev-list", "--first-parent", bad}, text)) return fail(text);
    const std::vector<std::string> history = mkcontract::splitLines(text);

    const fs::path tree = mkcontract::pathOf(workFolder(project)) / "bisect";
    std::error_code ec;
    fs::create_directories(tree.parent_path(), ec);
    own.run({"worktree", "remove", "--force", mkcontract::utf8Of(tree)}, text); // left by a search that was ended
    fs::remove_all(tree, ec);
    own.run({"worktree", "prune"}, text);
    if (!own.run({"worktree", "add", "--detach", "--force", mkcontract::utf8Of(tree), bad}, text)) return fail("git worktree: " + text);
    const Git copy{mkcontract::utf8Of(tree)};
    const fs::path folder = prefix.empty() ? tree : tree / mkcontract::pathOf(prefix);

    Project old = project;
    old.directory = mkcontract::utf8Of(folder.lexically_normal());
    while (!old.directory.empty() && (old.directory.back() == '/' || old.directory.back() == '\\')) old.directory.pop_back();
    old.engine = buildEngine(project); // a relative engine line would point somewhere else from the copy

    const auto tell = [&](const std::string& commit) {
        std::string shown, output;
        own.run({"log", "-1", "--format=%h %s", commit}, shown);
        // Back to what was committed first: the tests of the last step are in the way
        if (!copy.run({"reset", "--hard", "--quiet"}, output) || !copy.run({"clean", "-fdq", "-e", "build"}, output) || !copy.run({"checkout", "--detach", "--quiet", commit}, output)) {
            log("cannot check out " + shown + ": " + output);
            return Verdict::Skip;
        }
        if (mkcontract::pathExists(mkcontract::utf8Of(tree / ".gitmodules"))) copy.run({"submodule", "update", "--init", "--recursive"}, output);
        const BuildOutcome built = buildGame(project, old.directory, "Release", stopped);
        if (!built.ok) {
            log("does not build: " + shown + "\n" + lastLines(built.output, 8));
            return Verdict::Skip;
        }
        if (!copyTests(mkcontract::pathOf(project.directory) / "tests", mkcontract::pathOf(old.directory) / "tests")) {
            log("cannot copy the tests");
            return Verdict::Skip;
        }
        TestItem there_ = item;
        there_.file = mkcontract::utf8Of(mkcontract::pathOf(old.directory) / mkcontract::pathOf(item.file).lexically_relative(mkcontract::pathOf(project.directory)));
        RunTask task;
        std::string error;
        if (!itemTask(old, there_, {}, {}, task, error)) {
            log("cannot run at " + shown + ": " + error);
            return Verdict::Skip;
        }
        const TestResult r = runTask(task, stopped ? stopped : [] { return false; });
        if (!r.ended()) return Verdict::Skip;
        const bool passed = r.state != TestState::Failed;
        log(std::string(passed ? "passes: " : "fails:  ") + shown);
        return passed ? Verdict::Good : Verdict::Bad;
    };

    std::map<std::string, Verdict> told; // a commit is built once
    const auto at = [&](const std::string& commit) {
        const auto it = told.find(commit);
        return it != told.end() ? it->second : told[commit] = tell(commit);
    };
    std::vector<std::string> commits; // the ones between, oldest first
    const auto run = [&] {
        // Both ends first: an answer between two commits that don't differ in this test would name a commit that did nothing
        const Verdict newest = at(bad);
        if (stopped && stopped()) return fail("stopped");
        if (newest != Verdict::Bad) return fail(newest == Verdict::Good ? "the test passes at " + wanted + ": what breaks it isn't committed, or isn't in this repository (the engine, the PC)"
                                                                      : "the test can't run at " + wanted);
        if (!good.empty()) {
            const Verdict oldest = at(good);
            if (stopped && stopped()) return fail("stopped");
            if (oldest != Verdict::Good) {
                if (given) return fail(oldest == Verdict::Bad ? "the test fails at the good commit too: give an older one with --good, or the cause isn't in this repository"
                                                              : "the test can't run at the good commit");
                good.clear();
            }
        }
        // None known: 1, 2, 4, 8 ... commits back until one passes
        std::string newestBad = bad;
        for (size_t back = 1; good.empty(); back *= 2) {
            if (history.size() < 2) return fail("there is no earlier commit to compare with");
            const size_t i = std::min(back, history.size() - 1);
            const Verdict v = at(history[i]);
            if (stopped && stopped()) return fail("stopped");
            if (v == Verdict::Good) good = history[i];
            else if (i + 1 == history.size()) return fail("the test passes at no commit that was tried: the cause isn't in this repository, or the test is newer than the game");
            else if (v == Verdict::Bad) newestBad = history[i];
        }
        if (!own.run({"rev-list", "--first-parent", "--reverse", good + ".." + newestBad}, text)) return fail(text);
        commits = mkcontract::splitLines(text);
        if (commits.empty()) return fail("there is no commit between the two");
        log(std::to_string(commits.size()) + " commit(s) to look through");
        const BisectRange range = bisect(commits.size(), [&](size_t i) { return i + 1 == commits.size() ? Verdict::Bad : at(commits[i]); }, stopped);
        if (range.stopped) return fail("stopped");
        for (size_t i = range.first; i <= range.last; ++i) {
            std::string shown;
            own.run({"log", "-1", "--format=%h %ad %an: %s", "--date=short", commits[i]}, shown);
            out.commits.push_back(shown);
        }
        out.found = true;
        return out;
    };
    const BisectResult result = run();
    own.run({"worktree", "remove", "--force", mkcontract::utf8Of(tree)}, text);
    return result;
}

} // namespace mkqa
