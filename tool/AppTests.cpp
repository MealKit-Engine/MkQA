#include "App.h"
#include "AppParts.h"

#include "mkqa/Bisect.h"
#include "mkqa/Build.h"
#include "mkqa/Coverage.h"

#include <mkkit/Controls.h>
#include <mkkit/Jobs.h>
#include <mkkit/List.h>
#include <mkkit/Status.h>
#include <mkkit/Style.h>

#include <mkcontract/Project.h>
#include <mkcontract/Text.h>

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <system_error>
#include <utility>

// The tests: the list and how to run them, the picked one with its checks, the checklists, and the results of the builds so far
namespace mkqa::tool {
namespace {

constexpr double kBuildCheckSeconds = 5.0;

const char* stateLabel(TestState state) {
    switch (state) {
    case TestState::NotRun: return tr("not run");
    case TestState::Running: return tr("running");
    case TestState::Passed: return tr("passed");
    case TestState::Flaky: return tr("flaky");
    case TestState::Failed: return tr("failed");
    }
    return "?";
}

ImVec4 stateColor(TestState state) {
    switch (state) {
    case TestState::Passed: return mkkit::good();
    case TestState::Failed: return mkkit::danger();
    case TestState::Flaky:
    case TestState::Running: return mkkit::warning();
    case TestState::NotRun: break;
    }
    return ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
}

const char* changeLabel(TestChange::Kind kind) {
    switch (kind) {
    case TestChange::Kind::Broke: return tr("broke");
    case TestChange::Kind::Fixed: return tr("fixed");
    case TestChange::Kind::StillFailing: return tr("still failing");
    case TestChange::Kind::Flaky: return tr("flaky");
    case TestChange::Kind::New: return tr("new");
    case TestChange::Kind::Same: return tr("slower");
    }
    return "?";
}

std::string joined(const std::vector<std::string>& words) {
    std::string out;
    for (const std::string& w : words) out += (out.empty() ? "" : " ") + w;
    return out;
}

// A row of squares, one per build, the newest on the right. The sign says the same as the color
void historyStrip(const std::vector<const BuildRecord*>& builds, const std::string& id) {
    const float size = std::floor(ImGui::GetFontSize() * 1.1f), gap = 2.0f * form::dpi();
    const float width = ImGui::GetContentRegionAvail().x;
    const size_t fit = std::max<size_t>(1, static_cast<size_t>(std::max(0.0f, width) / (size + gap)));
    ImGui::PushID(id.c_str());
    for (size_t i = builds.size() > fit ? builds.size() - fit : 0; i < builds.size(); ++i) {
        const TestRecord* t = builds[i]->find(id);
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(size, size));
        ImDrawList& draw = *ImGui::GetWindowDrawList();
        const ImVec2 end(at.x + size, at.y + size);
        if (!t) draw.AddRect(at, end, ImGui::GetColorU32(ImGuiCol_Border), 3.0f * form::dpi());
        else {
            draw.AddRectFilled(at, end, ImGui::GetColorU32(stateColor(t->state)), 3.0f * form::dpi());
            const char* sign = t->state == TestState::Failed ? "x" : t->state == TestState::Flaky ? "~" : "";
            const ImVec2 text = ImGui::CalcTextSize(sign);
            draw.AddText(ImVec2(at.x + (size - text.x) * 0.5f, at.y + (size - text.y) * 0.5f), IM_COL32(0, 0, 0, 255), sign);
        }
        if (ImGui::IsItemHovered()) {
            std::string about = builds[i]->label() + "\n" + (t ? std::string(stateLabel(t->state)) + trf(", %.1f s", t->seconds) : std::string(tr("not run")));
            if (t && t->runs > 1) about += "\n" + trf("%u of %u runs failed", t->failedRuns, t->runs);
            if (t && !t->message.empty()) about += "\n" + t->message;
            ImGui::SetTooltip("%s", about.c_str());
        }
        if (i + 1 < builds.size()) ImGui::SameLine(0.0f, gap);
    }
    ImGui::PopID();
}

std::vector<uint32_t> wholeNumbers(const std::string& text) {
    std::vector<uint32_t> out;
    for (const double v : numberList(text)) out.push_back(static_cast<uint32_t>(std::max(0.0, v)));
    return out;
}

// What the engine says about a check that failed: "<file>:3 tick 300 playerCount == 2 (got 1)", "line 3 tick ..." from the history
struct FailedCheck {
    size_t line = 0; // in the file, from 1
    uint32_t tick = 0;
    std::string got, message;
};

std::vector<FailedCheck> failedChecks(const TestResult& r) {
    std::vector<FailedCheck> out;
    if (r.state != TestState::Failed && r.state != TestState::Flaky) return out;
    for (const std::string& m : r.failures) {
        const size_t at = m.find(" tick ");
        if (at == std::string::npos) continue;
        size_t from = at;
        while (from > 0 && m[from - 1] >= '0' && m[from - 1] <= '9') --from;
        FailedCheck f;
        f.line = std::strtoul(m.c_str() + from, nullptr, 10);
        f.tick = static_cast<uint32_t>(std::strtoul(m.c_str() + at + 6, nullptr, 10));
        if (const size_t got = m.rfind("(got "); got != std::string::npos && m.back() == ')') f.got = m.substr(got + 5, m.size() - got - 6);
        f.message = m;
        if (f.line) out.push_back(std::move(f));
    }
    return out;
}

} // namespace

const char* testKindLabel(TestKind kind) {
    switch (kind) {
    case TestKind::Scenario: return tr("Scenario");
    case TestKind::Performance: return tr("Performance test");
    case TestKind::Picture: return tr("Picture test");
    case TestKind::Save: return tr("Old save test");
    case TestKind::Screens: return tr("Screen check");
    }
    return "?";
}

const TestItem* App::selectedTest() const {
    const auto it = std::find_if(m_items.begin(), m_items.end(), [this](const TestItem& i) { return i.id == m_testSelected; });
    return it == m_items.end() ? nullptr : &*it;
}

std::vector<TestItem> App::shownTests() const {
    std::vector<std::string> tags;
    if (m_testFilter.rfind("tag ", 0) == 0) tags = {m_testFilter.substr(4)};
    for (const QaSettings::Suite& s : m_settings.suites)
        if (m_testFilter == "suite " + s.name) tags = s.tags;
    std::vector<TestItem> out;
    for (const TestItem& i : m_items)
        if (tagsMatch(i.tags, tags) && contains(i.id + " " + joined(i.tags), m_testSearch)) out.push_back(i);
    return out;
}

void App::refreshTests() {
    if (!m_project.valid) {
        m_items.clear();
        m_checklists.clear();
        return;
    }
    const std::vector<std::string> files = listScenarios(m_project);
    std::string key;
    std::vector<std::string> watched = files;
    watched.push_back(perfFile(m_project)), watched.push_back(shotsFile(m_project));
    for (const std::string& f : watched) {
        std::error_code ec;
        key += f + "|" + std::to_string(static_cast<long long>(std::filesystem::last_write_time(mkcontract::pathOf(f), ec).time_since_epoch().count())) + "\n"; // 128 bits on macOS
    }
    m_checklists = readChecklists(m_project);
    if (key == m_itemsKey) return;
    m_itemsKey = key;
    m_items = projectTests(m_project);
    m_testProblems.clear();
    m_perfTests = readPerfTests(m_project, &m_testProblems);
    m_shots = readShots(m_project, &m_testProblems);
    m_settings = readQaSettings(m_project); // the suites
    m_muted = readMuted(m_project);
    m_today = nowText();
}

void App::refreshHistory() {
    m_builds = m_project.valid ? readResults(resultsFolder(m_project, m_settings)) : std::vector<BuildRecord>();
    m_changes.clear();
    // Of the builds of this PC's kind: the one tested last here
    if (m_builds.empty()) return;
    size_t newest = m_builds.size() - 1;
    const std::string exe = headlessExe(m_project), id = exe.empty() ? std::string() : buildOf({}, exe).id;
    for (size_t i = 0; i < m_builds.size(); ++i)
        if (!id.empty() && m_builds[i].id == id) newest = i;
    for (TestChange& c : compareBuilds(m_builds, newest)) m_changes[c.id] = std::move(c);
    // The list keeps the last outcome of each test over a restart: the latest one of this system's builds
    for (const TestItem& item : m_items) {
        if (m_results.count(item.id) && !m_kept.count(item.id)) continue; // run in this session
        const BuildRecord* build = nullptr;
        const TestRecord* record = nullptr;
        for (const BuildRecord& b : m_builds)
            if (const TestRecord* t = b.find(item.id); t && b.system == m_builds[newest].system && (!record || t->date > record->date)) build = &b, record = t;
        if (!record) continue;
        TestResult r;
        r.id = item.id, r.file = item.file, r.state = record->state, r.seconds = record->seconds, r.runs = record->runs, r.failedRuns = record->failedRuns;
        if (!record->message.empty()) r.failures = {record->message};
        m_results[item.id] = std::move(r);
        m_kept[item.id] = {build->label(), record->date, !id.empty() && build->id != id};
    }
}

bool App::needBuild(const std::string& exe) {
    if (!exe.empty()) return false;
#if defined(_WIN32)
    const char* folder = "build\\windows\\Release\\bin";
#elif defined(__APPLE__)
    const char* folder = "build/macos/Release/bin";
#else
    const char* folder = "build/linux/Release/bin";
#endif
    setStatus(trf("Build the game first ([Build the Game] under Tests): nothing in %s", mkcontract::joinPath(buildRoot(m_project), folder).c_str()), true);
    return true;
}

void App::startTasks(std::vector<RunTask> tasks) {
    std::erase_if(tasks, [this](const RunTask& t) { // runs already
        const auto it = m_results.find(t.id);
        return it != m_results.end() && it->second.state == TestState::Running;
    });
    m_runner.add(std::move(tasks), static_cast<unsigned>(std::max(0, m_jobs)));
    pollRuns();
}

// The build that runs scenarios and random input; "" (with a status line) when it isn't built
std::string App::testExe() {
    if (!m_memoryCheck) {
        const std::string exe = headlessExe(m_project);
        return needBuild(exe) ? std::string() : exe;
    }
    const std::string exe = memoryExe(m_project);
    if (exe.empty()) setStatus(tr("Build the game with memory checks first: build.ps1 -Config Sanitize"), true);
    else memoryCheckEnvironment(), m_checkedResults = true;
    return exe;
}

const Muted* App::muted(const std::string& test) const { return mutedTest(m_muted, test, m_today); }

void App::startBuild(std::vector<TestItem> then) {
    if (m_job.running() || m_runner.left() > 0) {
        setStatus(tr("Wait for the tests, build or search that is running"), true);
        return;
    }
    std::string error;
    const std::vector<std::string> args = buildArgs(m_project, buildRoot(m_project), m_memoryCheck ? "Sanitize" : "Release", error);
    if (args.empty()) {
        setStatus(trf("Cannot build: %s", said(error).c_str()), true);
        return;
    }
    m_afterBuild = std::move(then);
    m_jobProject = m_project.directory;
    auto log = std::make_shared<BuildLog>();
    m_buildLog = log;
    const auto read = [log](const std::string& line, mkkit::JobProgress&) {
        constexpr size_t kMost = 256 * 1024; // the end is what says what went wrong
        const std::lock_guard<std::mutex> lock(log->mutex);
        log->text += line + "\n";
        if (log->text.size() > kMost) log->text.erase(0, log->text.find('\n', log->text.size() - kMost) + 1);
        if (!line.empty()) log->last = line;
        return false; // it stays in the job's output too
    };
    m_job.start({.label = tr("Building the game"), .args = args, .stop = mkkit::StopMode::Kill, .timeoutSeconds = 0, .key = "build", .after = {}, .quiet = false, .readProgress = read});
}

void App::startBisect(const std::string& test, bool engine) {
    if (m_job.running()) {
        setStatus(tr("Wait for the build or search that is running"), true);
        return;
    }
    const char* base = SDL_GetBasePath();
#if defined(_WIN32)
    const char* program = "MkQA.exe";
#else
    const char* program = "MkQA";
#endif
    m_bisectTest = test, m_bisectOutput.clear();
    m_jobProject = m_project.directory;
    std::vector<std::string> args = {mkcontract::joinPath(base ? base : "", program), "--project", m_project.directory, "--bisect", test};
    if (engine) args.push_back("--engine");
    m_job.start({.label = trf("Looking for the change that broke %s", test.c_str()), .args = args,
                 .stop = mkkit::StopMode::Ask, .timeoutSeconds = 0, .key = "bisect", .after = {}, .quiet = false, .readProgress = {}});
}

void App::startCoverageRun() {
    if (m_job.running() || m_runner.left() > 0) {
        setStatus(tr("Wait for the tests, build or search that is running"), true);
        return;
    }
    const char* base = SDL_GetBasePath();
#if defined(_WIN32)
    const char* program = "MkQA.exe";
#else
    const char* program = "MkQA";
#endif
    m_jobProject = m_project.directory;
    m_coverageOutput.clear();
    m_job.start({.label = tr("Measuring code coverage"), .args = {mkcontract::joinPath(base ? base : "", program), "--project", m_project.directory, "--run-tests", "--coverage", "--build"},
                 .stop = mkkit::StopMode::Ask, .timeoutSeconds = 0, .key = "coverage", .after = {}, .quiet = false, .readProgress = {}});
}

void App::installTool(const std::string& manager, const std::string& name) {
    if (m_job.running()) return;
    m_jobProject = m_project.directory;
    m_installing = name;
    m_job.start({.label = trf("Installing %s", name.c_str()), .args = {manager, "--install-tool", name}, .stop = mkkit::StopMode::Ask, .timeoutSeconds = 0, .key = "install", .after = {}, .quiet = false, .readProgress = {}});
}

void App::pollJob() {
    if (!m_job.takeFinished()) return;
    const std::vector<TestItem> then = std::exchange(m_afterBuild, {});
    if (m_jobProject != m_project.directory) return;
    const bool ok = m_job.exitCode() == 0 && !m_job.stopped();
    if (m_job.key() == "install") {
        if (m_job.stopped()) return;
        if (!ok) return setStatus(trf("Cannot install %s:\n%s", m_installing.c_str(), lastLines(m_job.output(), 4).c_str()), true);
        setStatus(trf("Installed %s", m_installing.c_str()), false);
        std::vector<TestItem> waiting;
        for (const TestItem& i : m_items)
            if (const auto it = m_results.find(i.id); it != m_results.end() && it->second.needs == m_installing) waiting.push_back(i);
        if (!waiting.empty()) run(waiting);
        return;
    }
    if (m_job.key() == "coverage") {
        m_coverageOutput = m_job.output();
        m_coverageRead = false;
        if (m_job.stopped()) return;
        Coverage now;
        const size_t why = m_coverageOutput.rfind("no coverage: ");
        if (why == std::string::npos && readCoverage(m_project, now)) setStatus(trf("The tests ran %d%% of the game's code", static_cast<int>(now.percent())), false);
        else setStatus(trf("Couldn't measure the coverage:\n%s", lastLines(m_coverageOutput, 4).c_str()), true);
        return;
    }
    if (m_job.key() == "bisect") {
        m_bisectOutput = m_job.output();
        if (m_job.stopped()) return;
        const size_t at = m_bisectOutput.rfind("BROKE ");
        if (ok && at != std::string::npos) setStatus(trf("Found the change that broke %s", m_bisectTest.c_str()), false);
        else setStatus(trf("Couldn't find the change that broke %s (see the test's Change tab)", m_bisectTest.c_str()), true);
        m_testSelected = m_bisectTest, m_testsPage = true;
        return;
    }
    m_sinceBuildCheck = 1e9;
    if (!ok) {
        if (!m_job.stopped()) {
            m_notices.add(trf("The build failed:\n%s", lastLines(m_job.output(), 8).c_str()), true, [this] { m_showBuildLog = true; });
            m_showBuildLog = true;
        }
        return;
    }
    m_changedSource.clear();
    m_notices.clear(); // "build it first" and the last failed build are over
    setStatus(tr("Built the game"), false);
    if (!then.empty()) runBuilt(then);
}

bool App::needsGame(const std::vector<TestItem>& items) const {
    return std::any_of(items.begin(), items.end(), [this](const TestItem& item) {
        if (item.kind != TestKind::Picture) return item.kind != TestKind::Screens;
        const auto shot = std::find_if(m_shots.begin(), m_shots.end(), [&](const Shot& s) { return s.name == item.name; });
        return shot == m_shots.end() || shot->game;
    });
}

void App::run(const std::vector<TestItem>& items) {
    const bool game = needsGame(items);
    const bool unbuilt = game && !m_memoryCheck && headlessExe(m_project).empty();
    if (m_buildFirst && game) startBuild(items);
    else if (unbuilt && !m_job.running() && !buildEngine(m_project).empty()) m_offerBuild = items;
    else runBuilt(items);
}

void App::drawBuildOffer() {
    if (!m_offerBuild.empty() && !ImGui::IsPopupOpen("##buildoffer")) ImGui::OpenPopup("##buildoffer");
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal("##buildoffer", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_AlwaysAutoResize)) {
        m_offerBuild.clear();
        return;
    }
    ImGui::TextUnformatted(tr("The game isn't built yet. Build it, then run the tests?"));
    ImGui::Spacing();
    if (mkkit::actionButton(kIconPlay, tr("Build and Run"), {.primary = true, .iconFont = iconFont})) {
        startBuild(std::exchange(m_offerBuild, {}));
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (mkkit::actionButton(kIconCancel, tr("Cancel"), {.iconFont = iconFont}) || mkkit::cancelPressed()) {
        m_offerBuild.clear();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

std::string App::buildLogText() const {
    if (!m_buildLog) return {};
    const std::lock_guard<std::mutex> lock(m_buildLog->mutex);
    return m_buildLog->text;
}

std::string App::lastBuildLine() const {
    if (!m_buildLog) return {};
    const std::lock_guard<std::mutex> lock(m_buildLog->mutex);
    return m_buildLog->last;
}

void App::drawBuildLog() {
    if (!m_showBuildLog || !m_buildLog) return;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(vp->WorkSize.x * 0.75f, vp->WorkSize.y * 0.7f), ImGuiCond_Appearing);
    if (ImGui::Begin((std::string(tr("Build Log")) + "###buildlog").c_str(), &m_showBuildLog, ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings)) {
        const std::string text = buildLogText();
        if (mkkit::actionButton(kIconCopy, tr("Copy"), {.iconFont = iconFont})) SDL_SetClipboardText(text.c_str());
        // Follows the newest line unless it was scrolled up
        ImGui::BeginChild("##log", ImVec2(0, 0), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
        const bool atEnd = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 4.0f;
        ImGui::TextUnformatted(text.c_str(), text.c_str() + text.size());
        if (atEnd) ImGui::SetScrollHereY(1.0f);
        ImGui::EndChild();
    }
    ImGui::End();
}

void App::runBuilt(const std::vector<TestItem>& items) {
    // Screen checks and scene pictures run without a game build
    if ((m_memoryCheck || needsGame(items)) && testExe().empty()) return;
    RunSettings settings{static_cast<unsigned>(m_retries), static_cast<unsigned>(std::max(1, m_repeat)), m_soakMinutes * 60.0, 0};
    settings.memoryCheck = m_memoryCheck;
    std::vector<RunTask> tasks;
    for (const TestItem& item : items) {
        std::string error;
        RunTask task;
        if (itemTask(m_project, item, m_builds, settings, task, error)) {
            tasks.push_back(std::move(task));
            continue;
        }
        TestResult& r = m_results[item.id];
        r = {};
        m_kept.erase(item.id);
        r.id = item.id, r.file = item.file, r.state = TestState::Failed, r.failures = {error};
        if (!task.needs.empty()) r.state = TestState::NotRun, r.needs = task.needs; // nothing wrong with the game
    }
    startTasks(std::move(tasks));
}

void App::runSelected() {
    if (const TestItem* item = selectedTest()) run({*item});
}

void App::openTestAtTick(const TestItem& item, uint32_t tick) {
    if (editorExe(m_project.engine).empty()) return startEditor({}, tick, item.id); // says what is missing
    std::string error;
    const std::string file = scenarioToRun(item, workFolder(m_project), error);
    if (file.empty()) return setStatus(trf("Cannot open %s: %s", item.id.c_str(), said(error).c_str()), true);
    std::string text;
    mkcontract::readFile(file, text);
    if (const std::string inputs = ScenarioDoc::parse(text).value("inputs"); !inputs.empty())
        return startEditor(mkcontract::joinPath(folderOf(file), inputs), tick, item.id);
    const std::string headless = headlessExe(m_project);
    if (needBuild(headless)) return;
    std::string name = item.id;
    for (char& c : name)
        if (std::string("<>:\"/\\|?* []=,").find(c) != std::string::npos) c = '_';
    const std::string recording = mkcontract::joinPath(workFolder(m_project), name + ".rec");
    std::error_code ec;
    std::filesystem::create_directories(mkcontract::pathOf(workFolder(m_project)), ec);
    std::filesystem::remove(mkcontract::pathOf(recording), ec);
    std::vector<std::string> args = scenarioArgs(headless, file, false);
    args.insert(args.end(), {"--record-inputs", recording});
    m_recording = std::async(std::launch::async, [args, recording, tick, id = item.id, project = m_project.directory] {
        mkkit::runProgram(args, {.stop = mkkit::StopMode::Kill, .timeoutSeconds = kScenarioTimeout, .stopRequested = {}, .progress = {}, .readProgress = {}, .commit = {}, .environment = {}});
        return Recorded{project, mkcontract::pathExists(recording) ? recording : std::string(), id, tick};
    });
}

void App::takeRecording() {
    if (!isReady(m_recording)) return;
    const Recorded done = m_recording.get();
    if (done.project != m_project.directory) return;
    if (done.file.empty()) setStatus(trf("The run of %s left no recording", done.name.c_str()), true);
    else startEditor(done.file, done.tick, done.name);
}

void App::updateExpected(const std::string& file) {
    const std::string headless = headlessExe(m_project);
    if (needBuild(headless)) return;
    RunTask t;
    t.id = baseName(file), t.file = file; // the scenario itself, also when only its variants are in the list
    if (const TestItem* item = selectedTest(); item && item->file == file) t.id = item->id;
    t.args = scenarioArgs(headless, file, true);
    m_updating.push_back(t.id);
    startTasks({std::move(t)});
}

void App::runRandom() {
    const std::string headless = testExe();
    if (headless.empty()) return;
    std::vector<RunTask> tasks;
    for (int i = 0; i < m_randomRuns; ++i) {
        const RandomInput input{static_cast<uint64_t>(m_randomSeed + i), static_cast<uint32_t>(m_randomPlayers), static_cast<uint32_t>(m_randomTicks), m_randomScene};
        std::string error;
        RunTask task;
        if (!randomTask(m_project, headless, input, {}, task, error)) {
            setStatus(trf("Cannot make random input: %s", said(error).c_str()), true);
            break;
        }
        if (m_memoryCheck) task.timeoutSeconds = kScenarioTimeout * 4;
        tasks.push_back(std::move(task));
    }
    m_randomSeed += m_randomRuns; // the next ones are new
    startTasks(std::move(tasks));
}

void App::runMpTest() {
    if (needBuild(gameExe(m_project))) return;
    std::vector<RunTask> tasks;
    const RunSettings settings{static_cast<unsigned>(m_retries), static_cast<unsigned>(std::max(1, m_repeat)), m_soakMinutes * 60.0, 0};
    for (const MpCase& c : mpMatrix(static_cast<uint32_t>(m_mpTicks), wholeNumbers(m_mpClients), wholeNumbers(m_mpLag), wholeNumbers(m_mpJitter), numberList(m_mpLoss)))
        tasks.push_back(mpTask(m_project, c, settings));
    if (!tasks.empty()) m_testSelected = tasks[0].id;
    startTasks(std::move(tasks));
}

void App::stopRuns() { m_runner.stop(); }

void App::pollRuns() {
    for (TestResult& r : m_runner.take()) {
        const std::string id = r.id;
        const auto updating = std::find(m_updating.begin(), m_updating.end(), id);
        const bool ended = r.state != TestState::Running;
        if (r.ended() && updating == m_updating.end()) m_finished.push_back(r);
        if (ended && updating != m_updating.end()) m_updating.erase(updating);
        if (std::none_of(m_items.begin(), m_items.end(), [&](const TestItem& i) { return i.id == id; }) && std::find(m_others.begin(), m_others.end(), id) == m_others.end())
            m_others.push_back(id);
        m_results[id] = std::move(r);
        m_kept.erase(id);
    }
    // One that is in the list by now (a report that was just saved as a scenario)
    std::erase_if(m_others, [this](const std::string& id) { return std::any_of(m_items.begin(), m_items.end(), [&](const TestItem& i) { return i.id == id; }); });
    if (m_finished.empty() || m_runner.left() > 0) return;
    const std::vector<TestResult> finished = std::exchange(m_finished, {});
    std::string build, error;
    for (const TestResult& r : finished)
        if (build.empty()) build = r.build;
    if (!m_remember || !m_project.valid) return; // a --frames run keeps nothing
    if (std::exchange(m_checkedResults, false)) return;
    if (build.empty() && headlessExe(m_project).empty()) return; // only checks that need no game: no build to keep them under
    if (build.empty()) build = askBuild(headlessExe(m_project)); // only mp_test ran: its games write to files
    if (!keepResults(resultsFolder(m_project, m_settings), buildOf(build, headlessExe(m_project)), finished, m_settings.results.empty() ? kKeptBuilds : 0, error))
        setStatus(trf("Cannot keep the results: %s", said(error).c_str()), true);
    refreshHistory();
}

void App::checkBuild(double dt) {
    m_sinceBuildCheck += dt;
    if (m_buildCheck.valid()) {
        if (m_remember && m_buildCheck.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        BuildCheck done = m_buildCheck.get();
        if (done.project == m_project.directory) m_changedSource = std::move(done.changed);
    }
    if (!m_testsVisible || !m_project.valid || m_sinceBuildCheck < kBuildCheckSeconds) return;
    m_sinceBuildCheck = 0.0;
    m_buildCheck = std::async(std::launch::async, [project = m_project] {
        const std::string exe = headlessExe(project);
        return BuildCheck{project.directory, exe.empty() ? std::string() : newerSource(project, exe)};
    });
}

bool App::hasResults() const {
    return m_runner.left() == 0 && std::any_of(m_results.begin(), m_results.end(), [this](const auto& r) { return r.second.ended() && !m_kept.count(r.first); });
}

void App::exportResults() { m_saveResults.saveFile(window, {{"JUnit XML", "xml"}}, mkcontract::joinPath(m_project.directory, "test-results.xml")); }

void App::exportHistory() { m_saveHistory.saveFile(window, {{"HTML", "html"}}, mkcontract::joinPath(m_project.directory, "test-history.html")); }

void App::writeResults(std::string path) {
    if (!mkcontract::pathOf(path).has_extension()) path += ".xml";
    std::vector<TestCase> cases;
    const auto add = [&](const std::string& id) {
        const auto it = m_results.find(id);
        TestResult none;
        none.id = id;
        cases.push_back(testCase(it == m_results.end() || m_kept.count(id) ? none : it->second)); // one that didn't run is in the file as skipped
    };
    for (const TestItem& i : m_items) add(i.id);
    for (const std::string& id : m_others) add(id);
    if (mkcontract::writeFile(path, junitXml(m_project.name.empty() ? "MealKitGame" : m_project.name, cases))) setStatus(trf("Saved the results to %s", path.c_str()), false);
    else setStatus(trf("Cannot write %s", path.c_str()), true);
}

void App::writeHistory(std::string path) {
    if (!mkcontract::pathOf(path).has_extension()) path += ".html";
    if (mkcontract::writeFile(path, htmlReport(m_project.name.empty() ? "MealKitGame" : m_project.name, m_builds, readPerfTests(m_project)))) {
        setStatus(trf("Saved the results to %s", path.c_str()), false);
        SDL_OpenURL(("file:///" + path).c_str());
    } else setStatus(trf("Cannot write %s", path.c_str()), true);
}

void App::saveAsScenario(const Report& report) {
    if (needBuild(headlessExe(m_project))) return;
    std::string path, error;
    if (!writeScenarioFromReport(report, m_project, path, error)) {
        setStatus(trf("Cannot save the scenario: %s", said(error).c_str()), true);
        return;
    }
    refreshTests();
    m_testSelected = baseName(path);
    updateExpected(path); // writes the checks
    m_selectTests = true;
    setStatus(trf("Saved tests/%s.scenario. Keep the checks that show the bug.", baseName(path).c_str()), false);
}

void App::drawTestsPanel() {
    m_testsVisible = false;
    bool* open = m_shell.dock.panel("Tests");
    if (!open) return;
    const bool visible = ImGui::Begin(panelTitle(kIconBeaker, "Tests").c_str(), open);
    m_testsVisible = visible;
    if (visible) {
        if (!m_reportsVisible || ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) m_testsPage = true;
        if (ImGui::IsWindowAppearing() || ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) m_detailNote = DetailNote::None;
        drawTests();
    }
    ImGui::End();
}

void App::drawRunSettings() {
    if (iconButton(kIconSettings, tr("Run Settings"), tr("How many tests run at once, and how often"))) ImGui::OpenPopup("##runsettings");
    if (!ImGui::BeginPopup("##runsettings")) return;
    ImGui::Dummy(ImVec2(360.0f * form::dpi(), 0.0f));
    form::label(tr("At once"), tr("Tests that run at the same time. 0: by the number of processor cores"));
    if (ImGui::InputInt("##jobs", &m_jobs)) m_jobs = std::clamp(m_jobs, 0, 64);
    form::label(tr("Retry"), tr("How often a failed test runs again. One that passes then is marked flaky"));
    if (ImGui::InputInt("##retry", &m_retries)) m_retries = std::clamp(m_retries, 0, 20);
    form::label(tr("Repeat"), tr("Runs every test this often and fails when one run fails, or when two runs don't come out the same"));
    if (ImGui::InputInt("##repeat", &m_repeat)) m_repeat = std::clamp(m_repeat, 1, 100000);
    form::label(tr("Soak (min)"), tr("Runs every test again and again for this many minutes"));
    if (ImGui::InputInt("##soak", &m_soakMinutes)) m_soakMinutes = std::clamp(m_soakMinutes, 0, 24 * 60);
    form::label(tr("Build first"), tr("Builds the game before every run, so the tests never run an old one"));
    ImGui::Checkbox("##buildfirst", &m_buildFirst);
    form::label(tr("Memory check"), tr("Runs tests and random input with the build that stops on memory errors (build.ps1 -Config Sanitize). Slower; the results aren't kept in the build history"));
    ImGui::Checkbox("##memory", &m_memoryCheck);
    ImGui::EndPopup();
}

void App::drawTests() {
    const std::vector<TestItem> shown = shownTests();
    ImGui::BeginDisabled(shown.empty());
    if (mkkit::actionButton(kIconPlay, tr("Run All"), {.primary = true, .iconFont = iconFont})) run(shown);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(m_runner.left() == 0);
    if (mkkit::actionButton(kIconStop, tr("Stop"), {.iconFont = iconFont})) stopRuns();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tr("Stops the running tests and cancels the waiting ones"));
    ImGui::SameLine();
    drawRunSettings();
    ImGui::SameLine();
    drawNewTest();
    ImGui::SameLine();
    ImGui::BeginDisabled(!hasResults());
    if (iconButton(kIconSave, tr("Export Results..."), tr("Writes the results as a JUnit XML file, which CI services and test tools read"))) exportResults();
    ImGui::EndDisabled();
    unsigned passed = 0, failed = 0, flaky = 0;
    for (const auto& [id, r] : m_results) passed += r.state == TestState::Passed, failed += r.state == TestState::Failed, flaky += r.state == TestState::Flaky;
    unsigned cant = 0;
    for (const auto& [id, r] : m_results) cant += !r.needs.empty();
    std::string counts = flaky ? trf("%u passed, %u flaky, %u failed", passed, flaky, failed) : trf("%u passed, %u failed", passed, failed);
    if (cant) counts += ", " + trf("%u can't run", cant);
    form::sameLineIfFits(ImGui::CalcTextSize(counts.c_str()).x); // a narrow panel: on the next line, not cut off
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", counts.c_str());

    if (!m_changedSource.empty()) {
        const std::filesystem::path changed = mkcontract::pathOf(m_changedSource).lexically_relative(mkcontract::pathOf(m_project.directory));
        const std::string file = changed.empty() || *changed.begin() == ".." ? m_changedSource : mkcontract::utf8Of(changed);
        ImGui::PushStyleColor(ImGuiCol_Text, mkkit::warning());
        ImGui::TextWrapped("%s", trf("The build is older than the code (%s changed): the tests run the old game. Build it again.", file.c_str()).c_str());
        ImGui::PopStyleColor();
    }
    if (!m_changedSource.empty() || (m_project.valid && !m_items.empty() && headlessExe(m_project).empty())) {
        ImGui::BeginDisabled(m_job.running() || m_runner.left() > 0);
        if (mkkit::actionButton(kIconPlay, tr("Build the Game"), {.iconFont = iconFont, .tooltip = tr("Runs the engine's build script for this project")})) startBuild({});
        ImGui::EndDisabled();
    }
    if (m_buildLog) {
        const bool building = m_job.running() && m_job.key() == "build";
        if (mkkit::actionButton(nullptr, tr("Build Log"), {.iconFont = iconFont})) m_showBuildLog = true;
        if (building) {
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s", lastBuildLine().c_str());
        }
    }

    for (const std::string& p : m_testProblems) {
        ImGui::PushStyleColor(ImGuiCol_Text, mkkit::warning());
        ImGui::TextWrapped("%s", trf("Cannot read %s", said(p).c_str()).c_str());
        ImGui::PopStyleColor();
    }

    // Which ones: a suite of the project, a tag, a word
    std::vector<std::string> tags;
    for (const TestItem& i : m_items)
        for (const std::string& t : i.tags)
            if (std::find(tags.begin(), tags.end(), t) == tags.end()) tags.push_back(t);
    if (!tags.empty() || !m_settings.suites.empty()) {
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
        if (ImGui::BeginCombo("##which", m_testFilter.empty() ? tr("All tests") : m_testFilter.substr(m_testFilter.find(' ') + 1).c_str())) {
            if (ImGui::Selectable(tr("All tests"), m_testFilter.empty())) m_testFilter.clear();
            if (!m_settings.suites.empty()) ImGui::SeparatorText(tr("Suites"));
            for (const QaSettings::Suite& s : m_settings.suites)
                if (ImGui::Selectable((s.name + "##suite").c_str(), m_testFilter == "suite " + s.name)) m_testFilter = "suite " + s.name;
            if (!tags.empty()) ImGui::SeparatorText(tr("Tags"));
            for (const std::string& t : tags)
                if (ImGui::Selectable((t + "##tag").c_str(), m_testFilter == "tag " + t)) m_testFilter = "tag " + t;
            ImGui::EndCombo();
        }
        ImGui::SameLine();
    }
    mkkit::searchField("##testsearch", tr("Search name, tag"), m_testSearch, sizeof(m_testSearch), {.shown = static_cast<int>(shown.size()), .total = static_cast<int>(m_items.size())});

    // The sections below keep their height: what is left is the list's
    static float below = 0.0f;
    const float height = std::max(ImGui::GetContentRegionAvail().y - below - ImGui::GetStyle().ItemSpacing.y, ImGui::GetFrameHeight() * 4.0f);
    ImGui::BeginChild("##scenarios", ImVec2(0, height));
    if (m_items.empty() && m_others.empty()) {
        mkkit::emptyState(tr("No tests yet. Add one with [New Test...], or save a scenario from a report ([Save as Scenario]) or from editor play."));
    } else if (shown.empty() && m_others.empty()) {
        mkkit::noMatches();
    }
    const auto row = [&](const std::string& id, const std::string& about, const TestItem* item) {
        const auto it = m_results.find(id);
        const TestState state = it == m_results.end() ? TestState::NotRun : it->second.state;
        const bool cantRun = it != m_results.end() && !it->second.needs.empty();
        std::string detail = about;
        const auto add = [&](const std::string& s) { detail += (detail.empty() ? "" : ", ") + s; };
        if (it != m_results.end() && it->second.runs > 1 && !m_kept.count(id)) add(trf("%u of %u runs failed", it->second.failedRuns, it->second.runs));
        if (const auto kept = m_kept.find(id); kept != m_kept.end() && (kept->second.older || !m_changedSource.empty())) add(tr("older build"));
        if (const auto change = m_changes.find(id); change != m_changes.end() && state != TestState::Running) {
            const TestChange& c = change->second;
            if (c.kind == TestChange::Kind::Broke && !c.since.empty()) add(trf("broke after %s", c.since.c_str()));
            else if (c.kind == TestChange::Kind::StillFailing || c.kind == TestChange::Kind::Fixed || c.slower()) add(changeLabel(c.kind));
        }
        ImGui::PushID(id.c_str());
        const mkkit::ListRowResult r = mkkit::listRow({.id = "test", .name = id, .detail = detail, .state = cantRun ? tr("can't run") : stateLabel(state), .stateColor = cantRun ? mkkit::warning() : stateColor(state), .picture = {}, .selected = m_testSelected == id});
        if (r.clicked) m_testSelected = id;
        if (r.opened && item) run({*item});
        if (ImGui::BeginPopupContextItem("##testmenu")) {
            m_testSelected = id; // the commands act on the selected test
            mkkit::Commands& c = m_shell.commands;
            c.menuItem("Run", false, kIconPlay);
            if (item && item->kind == TestKind::Picture) c.menuItem("Approve Picture");
            else if (item && item->kind == TestKind::Performance) c.menuItem("Accept as Usual");
            else c.menuItem("Update Expected");
            c.menuItem("Show File", false, kIconFolderOpen);
            ImGui::EndPopup();
        }
        ImGui::PopID();
    };
    for (const TestItem& i : shown) row(i.id, joined(i.tags), &i);
    for (const std::string& id : m_others) row(id, {}, nullptr);
    ImGui::EndChild();

    const float top = ImGui::GetCursorPosY();
    drawRandom();
    drawMpTest();
    below = ImGui::GetCursorPosY() - top;
}

void App::drawRandom() {
    if (!form::foldSection(tr("Random input"), trf("%d run(s), %d player(s)", m_randomRuns, m_randomPlayers).c_str())) return;
    form::label(tr("Runs"), tr("Each with other input. It fails when the game crashes, hangs, or doesn't come out the same twice"));
    if (ImGui::InputInt("##runs", &m_randomRuns)) m_randomRuns = std::clamp(m_randomRuns, 1, 1000);
    form::label(tr("Players"));
    if (ImGui::InputInt("##players", &m_randomPlayers)) m_randomPlayers = std::clamp(m_randomPlayers, 1, 8);
    form::label(tr("Ticks"));
    if (ImGui::InputInt("##ticks", &m_randomTicks, 300)) m_randomTicks = std::clamp(m_randomTicks, 30, 1000000);
    form::label(tr("Seed"), tr("Of the first run. The same seed gives the same input again"));
    if (ImGui::InputInt("##seed", &m_randomSeed)) m_randomSeed = std::max(m_randomSeed, 0);
    form::label(tr("Scene"));
    mkkit::assetField("##scene", m_randomScene, m_scenes);
    if (mkkit::actionButton(kIconPlay, tr("Run with Random Input"), {.iconFont = iconFont})) runRandom();
}

void App::drawMpTest() {
    const std::vector<MpCase> cases = mpMatrix(static_cast<uint32_t>(m_mpTicks), wholeNumbers(m_mpClients), wholeNumbers(m_mpLag), wholeNumbers(m_mpJitter), numberList(m_mpLoss));
    if (!form::foldSection(tr("Multiplayer test (mp_test)"), cases.size() == 1 ? cases[0].clients == 3 ? tr("3 clients") : mpCaseName(cases[0]).c_str() : trf("%u combinations", static_cast<unsigned>(cases.size())).c_str())) return;
    const char* several = tr("Several numbers with commas: every combination runs");
    form::label(tr("clients"), several);
    inputText("##clients", m_mpClients, "1, 3");
    form::label(tr("Lag (ms)"), several);
    inputText("##lag", m_mpLag, "0, 80");
    form::label(tr("Jitter (ms)"), several);
    inputText("##jitter", m_mpJitter, "0, 20");
    form::label(tr("Loss (%)"), several);
    inputText("##loss", m_mpLoss, "0, 2");
    form::label(tr("Ticks"));
    if (ImGui::InputInt("##mpticks", &m_mpTicks, 300)) m_mpTicks = std::clamp(m_mpTicks, 60, 100000);
    if (mkkit::actionButton(kIconPlay, tr("Run mp_test"), {.iconFont = iconFont})) runMpTest();
    ImGui::SetItemTooltip("%s", tr("Host + clients with bot input on this PC, headless: passes when every peer has the same state hash"));
    if (cases.size() > 1) {
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", trf("%u combinations", static_cast<unsigned>(cases.size())).c_str());
    }
}

void App::editScenario(const std::function<void(ScenarioDoc&)>& edit) {
    ScenarioDoc doc = ScenarioDoc::parse(m_scenario.text);
    edit(doc);
    const std::string text = doc.text();
    if (text == m_scenario.text) return;
    if (!mkcontract::writeFile(m_scenario.file, text)) {
        setStatus(trf("Cannot write %s", m_scenario.file.c_str()), true);
        return;
    }
    m_scenario.undo.push_back(std::exchange(m_scenario.text, text));
    m_scenario.redo.clear();
    refreshTests();
}

void App::stepScenario(bool back) {
    std::vector<std::string>& from = back ? m_scenario.undo : m_scenario.redo;
    if (from.empty() || !mkcontract::writeFile(m_scenario.file, from.back())) return;
    (back ? m_scenario.redo : m_scenario.undo).push_back(std::exchange(m_scenario.text, from.back()));
    from.pop_back();
    refreshTests();
}

void App::readFields(uint32_t tick) {
    if (isReady(m_fieldsRead)) m_fields = m_fieldsRead.get();
    const std::string headless = headlessExe(m_project);
    const ScenarioDoc doc = ScenarioDoc::parse(m_scenario.text);
    const std::string key = headless + "|" + m_scenario.file + "|" + doc.value("seed") + "|" + doc.value("scene") + "|" + doc.value("inputs") + "|" + std::to_string(tick);
    if (key == m_fields.key || key == m_fieldsAsked || m_fieldsRead.valid()) return;
    if (headless.empty()) {
        m_fields = {};
        m_fields.key = key, m_fields.error = tr("the game isn't built");
        return;
    }
    m_fieldsAsked = key;
    m_fieldsRead = std::async(std::launch::async, [key, headless, doc, tick, project = m_project, folder = mkcontract::utf8Of(mkcontract::pathOf(m_scenario.file).parent_path())] {
        Fields f;
        static_cast<StateFields&>(f) = readStateFields(project, headless, doc, folder, tick);
        f.key = key;
        return f;
    });
}

void App::drawFieldPicker(ScenarioCheck& check, bool& changed) {
    if (mkkit::iconButton("...", tr("Pick Field"), {.iconFont = iconFont, .detail = tr("The fields of the game's state, with their values at that tick")})) {
        m_fieldSearch[0] = 0;
        m_fieldsAsked.clear();
        ImGui::OpenPopup("##fields");
    }
    ImGui::SetNextWindowSize(ImVec2(460.0f * form::dpi(), 420.0f * form::dpi()));
    if (!ImGui::BeginPopup("##fields")) return;
    const double at = std::strtod(check.when.c_str(), nullptr);
    const uint32_t tick = static_cast<uint32_t>(std::max(0.0, check.when.ends_with('s') ? std::round(at * m_project.tickRate) : at));
    readFields(tick);
    mkkit::searchField("##fieldsearch", tr("Search field"), m_fieldSearch, sizeof(m_fieldSearch), {.focus = ImGui::IsWindowAppearing()});
    if (m_fieldsRead.valid()) mkkit::spinner();
    else if (!m_fields.error.empty()) ImGui::TextWrapped("%s", trf("Cannot read the fields: %s", said(m_fields.error).c_str()).c_str());
    else if (ImGui::BeginChild("##fieldlist")) {
        for (const auto& [path, value] : m_fields.list) {
            if (!contains(path, m_fieldSearch)) continue;
            ImGui::PushID(path.c_str());
            if (ImGui::Selectable(path.c_str())) {
                check.path = path;
                check.value = value;
                changed = true;
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine(ImGui::GetContentRegionAvail().x * 0.62f);
            ImGui::TextDisabled("%s", value.c_str());
            ImGui::PopID();
        }
        ImGui::EndChild();
    } else ImGui::EndChild();
    ImGui::EndPopup();
}

void App::drawChecks(const TestItem& item) {
    // The file is the state: what another program writes shows here too, and a change here is written when a field is left
    if (std::string text; !ImGui::IsAnyItemActive() && mkcontract::readFile(item.file, text) && (m_scenario.file != item.file || m_scenario.text != text)) {
        if (m_scenario.file != item.file) m_scenario = {};
        m_scenario.file = item.file;
        m_scenario.text = std::move(text);
        m_scenario.undo.clear(), m_scenario.redo.clear();
    }
    if (m_scenario.file != item.file) return;
    const ScenarioDoc doc = ScenarioDoc::parse(m_scenario.text);
    ImGui::BeginChild("##checks");
    ImGui::PushID(item.file.c_str());
    for (const std::string& p : doc.problems()) ImGui::TextColored(mkkit::danger(), "%s", said(p).c_str());

    // A field shows the file until it is typed in: the text of the one being typed in is kept apart
    static std::string typing;
    static ImGuiID typed = 0;
    const auto field = [&](const char* id, const std::string& value, const char* hint) -> std::pair<bool, std::string> {
        const ImGuiID here = ImGui::GetID(id);
        std::string text = typed == here ? typing : value;
        const TextEdit e = inputText(id, text, hint);
        if (e.typing) typed = here, typing = text;
        else if (typed == here) typed = 0;
        return {e.changed && text != value, text};
    };
    const auto setting = [&](const char* name, const char* key, const char* about, const char* hint) {
        form::label(name, about);
        if (const auto [changed, text] = field((std::string("##") + key).c_str(), doc.value(key), hint); changed) editScenario([&](ScenarioDoc& d) { d.setValue(key, text); });
    };
    { // typed like the others, or picked
        form::label(tr("Scene"));
        const float button = ImGui::GetFrameHeight(), gap = ImGui::GetStyle().ItemInnerSpacing.x;
        ImGui::SetNextItemWidth(std::max(button, ImGui::CalcItemWidth() - button - gap));
        if (const auto [changed, text] = field("##scene", doc.value("scene"), tr("the project's first scene")); changed) editScenario([&](ScenarioDoc& d) { d.setValue("scene", text); });
        ImGui::SameLine(0.0f, gap);
        if (iconButton(kIconFolderOpen, tr("Pick a scene"))) ImGui::OpenPopup("##pickscene");
        if (std::string picked = doc.value("scene"); m_scenes.popup("##pickscene", picked)) editScenario([&](ScenarioDoc& d) { d.setValue("scene", picked); });
    }
    setting(tr("Seed"), "seed", nullptr, "1");
    setting(tr("Recording"), "inputs", tr("An input recording beside the file. Without one the bot plays"), tr("none, the bot plays"));
    setting(tr("Ticks"), "ticks", nullptr, tr("to the last check"));
    form::label(tr("Tags"), tr("Words to pick tests by: here, in the suites of qa/settings.txt and with --tag"));
    if (const auto [changed, text] = field("##tags", joined(doc.tags()), "smoke slow"); changed) editScenario([&](ScenarioDoc& d) { d.setTags(mkcontract::splitWords(text)); });
    static constexpr const char* kVariants[][2] = {{"seed", "1 2 3"}, {"scene", "scenes/a.scene scenes/b.scene"}, {"ticks", "300 900"}, {"inputs", "a.rec b.rec"}};
    for (const auto& [key, hint] : kVariants) {
        std::string values;
        for (const ScenarioDoc::Param& p : doc.params())
            if (p.key == key) values = joined(p.values);
        if (values.empty() && std::string(key) != "seed" && doc.params().empty()) continue; // the usual one stands for the others
        form::label(trf("Variants: %s", key).c_str(), tr("Several values with spaces: the test runs once with each"));
        if (const auto [changed, text] = field((std::string("##variants ") + key).c_str(), values, hint); changed) editScenario([&](ScenarioDoc& d) { d.setParam(key, mkcontract::splitWords(text)); });
    }

    form::section(tr("Checks"));
    if (ImGui::BeginTable("##checktable", 5, ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn(tr("Tick or time"), ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 5.0f);
        ImGui::TableSetupColumn(tr("Field"), 0, 3.0f);
        ImGui::TableSetupColumn("##op", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 3.5f);
        ImGui::TableSetupColumn(tr("Value"), 0, 2.0f);
        ImGui::TableSetupColumn("##delete", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFrameHeight());
        ImGui::TableHeadersRow();
        const auto row = [&](ScenarioCheck& c, const std::string& got = {}) { // got: what a failing check found
            bool changed = false;
            const auto cell = [&](const char* id, std::string& value, const char* hint, float beside = 0.0f) {
                ImGui::SetNextItemWidth(beside > 0.0f ? -beside - ImGui::GetStyle().ItemInnerSpacing.x : -FLT_MIN);
                if (const auto [edited, text] = field(id, value, hint); edited) value = mkcontract::trim(text), changed = true;
            };
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            cell("##when", c.when, "300, 2.5s");
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemInnerSpacing.x);
            if (const auto [edited, text] = field("##path", c.path, "slots[0].falls"); edited) c.path = mkcontract::trim(text), changed = true;
            ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
            drawFieldPicker(c, changed);
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::BeginCombo("##opcombo", c.op.c_str(), ImGuiComboFlags_NoArrowButton)) {
                for (const char* op : kScenarioOps)
                    if (ImGui::Selectable(op, c.op == op)) c.op = op, changed = true;
                ImGui::EndCombo();
            }
            ImGui::TableNextColumn();
            const std::string had = got.empty() ? std::string() : trf("got %s", got.c_str());
            cell("##value", c.value, "0", had.empty() ? 0.0f : ImGui::CalcTextSize(had.c_str()).x);
            if (!had.empty()) {
                ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(mkkit::danger(), "%s", had.c_str());
            }
            ImGui::TableNextColumn();
            return changed;
        };
        std::vector<FailedCheck> failed;
        if (const auto it = m_results.find(item.id); it != m_results.end()) failed = failedChecks(it->second);
        for (const ScenarioDoc::Check& check : doc.checks()) {
            ImGui::PushID(static_cast<int>(check.line));
            ScenarioCheck c = check.check;
            // The failing check is marked, with what the game had instead. Not when the line says something else by now
            const auto f = std::find_if(failed.begin(), failed.end(), [&](const FailedCheck& x) { return x.line == check.line + 1 && x.message.find(" " + check.check.path + " ") != std::string::npos; });
            const bool edited = row(c, f == failed.end() ? std::string() : f->got);
            if (f != failed.end()) {
                ImVec4 red = mkkit::danger();
                red.w = 0.22f;
                ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, ImGui::GetColorU32(red));
            }
            if (edited) {
                if (const std::string problem = checkProblem(c); problem.empty()) editScenario([&](ScenarioDoc& d) { d.setCheck(check.line, c); });
                else setStatus(trf("Not saved: %s", said(problem).c_str()), true);
            }
            if (mkkit::iconButton(kIconDelete, tr("Remove Check"), {.iconFont = iconFont})) editScenario([&](ScenarioDoc& d) { d.removeLine(check.line); });
            ImGui::PopID();
        }
        // The row for a new one
        ImGui::PushID("new");
        row(m_scenario.added);
        const std::string problem = checkProblem(m_scenario.added);
        ImGui::BeginDisabled(!problem.empty());
        if (mkkit::iconButton(kIconAdd, tr("Add Check"), {.iconFont = iconFont})) {
            const ScenarioCheck added = m_scenario.added;
            editScenario([&](ScenarioDoc& d) { d.addCheck(added); });
            m_scenario.added.path.clear(), m_scenario.added.value.clear();
        }
        ImGui::EndDisabled();
        ImGui::PopID();
        ImGui::EndTable();
    }
    ImGui::PopID();
    ImGui::EndChild();
}

void App::drawTestHistory(const std::string& id) {
    std::vector<const BuildRecord*> builds;
    for (const BuildRecord& b : m_builds)
        if (b.find(id)) builds.push_back(&b);
    if (builds.empty()) {
        mkkit::emptyState(tr("No results yet. Every run is kept with the build it ran in."));
        return;
    }
    historyStrip(builds, id);
    ImGui::Spacing();
    if (!ImGui::BeginTable("##results", 5, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit)) return;
    for (const char* name : {tr("Build"), tr("Result"), tr("Time"), tr("Runs")}) ImGui::TableSetupColumn(name);
    ImGui::TableSetupColumn(tr("Why"), ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableHeadersRow();
    for (size_t i = builds.size(); i-- > 0;) {
        const TestRecord& t = *builds[i]->find(id);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(builds[i]->label().c_str());
        ImGui::SetItemTooltip("%s %s", builds[i]->system.c_str(), t.date.c_str());
        ImGui::TableNextColumn();
        ImGui::TextColored(stateColor(t.state), "%s", stateLabel(t.state));
        ImGui::TableNextColumn();
        ImGui::Text("%.1f s", t.seconds);
        ImGui::TableNextColumn();
        if (t.failedRuns) ImGui::TextUnformatted(trf("%u, %u failed", t.runs, t.failedRuns).c_str());
        else ImGui::Text("%u", t.runs);
        ImGui::TableNextColumn();
        ImGui::TextWrapped("%s", said(t.message).c_str());
    }
    ImGui::EndTable();
}

void App::drawTestDetail() {
    if (m_testSelected.empty()) {
        mkkit::emptyState(tr("Pick a test. Double-click runs it."));
        return;
    }
    const auto it = m_results.find(m_testSelected);
    const TestResult r = it == m_results.end() ? TestResult{} : it->second;
    const TestItem* selected = selectedTest();
    ImGui::TextUnformatted(m_testSelected.c_str());
    ImGui::SameLine();
    ImGui::TextColored(r.needs.empty() ? stateColor(r.state) : mkkit::warning(), "%s", r.needs.empty() ? stateLabel(r.state) : tr("can't run"));
    if (r.ended() && r.checks > 0) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", trf("%u check(s), %u failed", r.checks, r.failed).c_str());
    }
    if (r.runs > 1 && !m_kept.count(m_testSelected)) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", trf("%u of %u runs failed", r.failedRuns, r.runs).c_str());
    }
    if (const auto kept = m_kept.find(m_testSelected); kept != m_kept.end()) {
        const bool older = kept->second.older || !m_changedSource.empty();
        const std::string when = trf("From the run of %s, build %s", kept->second.date.c_str(), kept->second.build.c_str());
        ImGui::TextDisabled("%s", older ? (when + " (" + tr("older build") + ")").c_str() : when.c_str());
    }
    const TestItem item = selected ? *selected : TestItem{};
    if (selected) {
        ImGui::BeginDisabled(r.state == TestState::Running);
        if (mkkit::actionButton(kIconPlay, tr("Run"), {.iconFont = iconFont})) run({item});
        ImGui::SameLine();
        if (item.kind == TestKind::Picture) {
            ImGui::BeginDisabled(!mkcontract::pathExists(shotPicture(m_project, item.id)));
            if (mkkit::actionButton(kIconAccept, tr("Approve Picture"), {.primary = r.state == TestState::Failed, .iconFont = iconFont, .tooltip = tr("What the last run drew is what the next ones should look like")})) approvePictures({item});
            ImGui::EndDisabled();
        } else if (item.kind == TestKind::Performance) {
            ImGui::BeginDisabled(perfSeries(m_builds, item.id).empty());
            if (mkkit::actionButton(kIconAccept, tr("Accept as Usual"), {.iconFont = iconFont, .tooltip = tr("The next builds are compared with the numbers of the last run (when the game does more on purpose)")})) acceptNumbers(item);
            ImGui::EndDisabled();
        } else if (item.kind == TestKind::Scenario && iconButton(kIconAccept, tr("Update Expected"), tr("Rewrites the == values in the file with the current results (when the rules changed on purpose)"))) updateExpected(item.file);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (item.kind == TestKind::Scenario) {
            ImGui::BeginDisabled(m_scenario.undo.empty() || m_scenario.file != item.file);
            if (iconButton(kIconUndo, tr("Undo Test Change"))) stepScenario(true);
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(m_scenario.redo.empty() || m_scenario.file != item.file);
            if (iconButton(kIconRedo, tr("Redo Test Change"))) stepScenario(false);
            ImGui::EndDisabled();
            ImGui::SameLine();
        }
    }
    if (!r.file.empty() || selected) {
        const std::string file = selected ? item.file : r.file;
        if (iconButton(kIconFolderOpen, tr("Show File"), tr("Opens the folder that holds the file"))) SDL_OpenURL(("file:///" + folderOf(file)).c_str());
    }
    drawMute(r);
    if (selected && item.kind == TestKind::Scenario && m_opensAtTick) {
        if (const std::vector<FailedCheck> failed = failedChecks(r); !failed.empty()) {
            const uint32_t tick = std::min_element(failed.begin(), failed.end(), [](const FailedCheck& a, const FailedCheck& b) { return a.tick < b.tick; })->tick;
            ImGui::BeginDisabled(m_recording.valid());
            if (mkkit::actionButton(kIconLaunch, trf("Open at Tick %u", tick).c_str(), {.primary = true, .iconFont = iconFont, .tooltip = tr("The editor plays this test up to the first failing check and pauses there")}))
                openTestAtTick(item, std::max<uint32_t>(1, tick));
            ImGui::EndDisabled();
            if (m_recording.valid()) {
                ImGui::SameLine();
                mkkit::spinner();
                ImGui::SameLine();
                ImGui::TextDisabled("%s", tr("Recording the run..."));
            }
        }
    }
    if (selected && r.state == TestState::Failed && item.kind != TestKind::Performance && buildRoot(m_project) == m_project.directory) {
        ImGui::BeginDisabled(m_job.running());
        if (mkkit::actionButton(kIconHistory, tr("Find the Change"), {.iconFont = iconFont, .tooltip = tr("Builds earlier commits in a copy of the repository and runs this test on them, to name the commit that broke it. Takes a few builds")}))
            startBisect(item.id, false);
        const std::string engine = buildEngine(m_project);
        if (!engine.empty() && mkcontract::pathExists(mkcontract::joinPath(engine, ".git"))) {
            ImGui::SameLine();
            if (mkkit::actionButton(kIconHistory, tr("Search the Engine"), {.iconFont = iconFont, .tooltip = tr("The same search through the engine's commits, with the game as it is now. For a test that broke after an engine update")}))
                startBisect(item.id, true);
        }
        ImGui::EndDisabled();
    }
    ImGui::PushStyleColor(ImGuiCol_Text, r.state == TestState::Failed ? mkkit::danger() : mkkit::warning());
    for (const std::string& line : r.failures) ImGui::TextWrapped("%s", said(line).c_str());
    ImGui::PopStyleColor();
    if (!r.needs.empty()) {
        if (const std::string manager = mkcontract::installedManager(); !manager.empty()) {
            ImGui::BeginDisabled(m_job.running());
            if (mkkit::actionButton(kIconAdd, trf("Install %s", r.needs.c_str()).c_str(), {.primary = true, .iconFont = iconFont, .tooltip = tr("MkManager installs it, then the tests that wait for it run")}))
                installTool(manager, r.needs);
            ImGui::EndDisabled();
        }
    }
    if (!ImGui::BeginTabBar("##testtabs")) return;
    if (selected && item.kind != TestKind::Save && item.kind != TestKind::Screens && ImGui::BeginTabItem(item.kind == TestKind::Picture ? tr("Picture") : item.kind == TestKind::Performance ? tr("Numbers") : tr("Test"))) {
        if (item.kind == TestKind::Picture) drawPicture(item);
        else if (item.kind == TestKind::Performance) drawPerformance(item);
        else drawChecks(item);
        ImGui::EndTabItem();
    }
    if (selected && item.kind != TestKind::Screens && ImGui::BeginTabItem(tr("File"))) {
        std::string text;
        mkcontract::readFile(item.file, text);
        outputBox("##file", text);
        ImGui::EndTabItem();
    }
    if (!m_bisectOutput.empty() && m_bisectTest == m_testSelected && ImGui::BeginTabItem(tr("Change"), nullptr, ImGuiTabItemFlags_None)) {
        outputBox("##change", m_bisectOutput);
        ImGui::EndTabItem();
    }
    if (!r.output.empty() && ImGui::BeginTabItem(tr("Output"))) {
        outputBox("##out", r.output);
        ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem(tr("Builds"))) {
        drawTestHistory(m_testSelected);
        ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
}

void App::drawChecklistsPanel() {
    bool* open = m_shell.dock.panel("Checklists");
    if (!open) return;
    if (!ImGui::Begin(panelTitle(kIconChecklist, "Checklists").c_str(), open) || !m_project.valid) {
        ImGui::End();
        return;
    }
    if (ImGui::IsWindowAppearing()) m_detailNote = DetailNote::Checklists;
    const auto make = [this] {
        if (mkkit::actionButton(kIconAdd, tr("New Checklist..."), {.iconFont = iconFont})) {
            m_newChecklist = tr("Before a release");
            ImGui::OpenPopup("##newchecklist");
        }
        if (!ImGui::BeginPopup("##newchecklist")) return;
        ImGui::SetNextItemWidth(260.0f * form::dpi());
        inputText("##name", m_newChecklist, tr("name"));
        ImGui::SameLine();
        ImGui::BeginDisabled(m_newChecklist.empty());
        if (mkkit::actionButton(nullptr, tr("Add"), {.primary = true, .iconFont = iconFont})) {
            std::string path, error;
            if (writeNewChecklist(m_project, m_newChecklist, path, error)) {
                m_checklist = path;
                SDL_OpenURL(("file:///" + path).c_str());
            } else setStatus(trf("Cannot make the checklist: %s", said(error).c_str()), true);
            refreshTests();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::EndPopup();
    };
    if (m_checklists.empty()) {
        mkkit::emptyState(tr("No checklists yet: what people check by hand, in qa/checklists/ of the project."), make);
        ImGui::End();
        return;
    }
    auto list = std::find_if(m_checklists.begin(), m_checklists.end(), [this](const Checklist& c) { return c.file == m_checklist; });
    if (list == m_checklists.end()) list = m_checklists.begin(), m_checklist = list->file;
    m_records = readCheckRecords(*list);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14.0f);
    if (ImGui::BeginCombo("##checklist", list->title.c_str())) {
        for (const Checklist& c : m_checklists)
            if (ImGui::Selectable((c.title + "##" + c.name).c_str(), c.file == list->file)) m_checklist = c.file;
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (iconButton(kIconLaunch, tr("Edit Checklist"), tr("Opens the text file: \"## section\" and \"- item\" lines"))) SDL_OpenURL(("file:///" + list->file).c_str());
    form::sameLineIfFits(mkkit::actionButtonWidth(kIconAdd, tr("New Checklist..."), {.iconFont = iconFont}));
    make();

    // The build the answers are for: the one that is built now
    if (m_fields.build.empty() && !m_fieldsRead.valid()) readFields(1);
    if (isReady(m_fieldsRead)) m_fields = m_fieldsRead.get();
    const std::string build = m_fields.build.empty() ? std::string() : buildOf(m_fields.build, headlessExe(m_project)).label();
    if (build.empty()) ImGui::TextDisabled("%s", m_fieldsRead.valid() ? tr("Asking the game for its version...") : tr("Build the game: an answer belongs to a build"));
    else {
        size_t done = 0;
        for (const Checklist::Item& i : list->items) done += lastRecord(m_records, i.text, build) != nullptr;
        ImGui::TextDisabled("%s", trf("Build %s: %u of %u checked", build.c_str(), static_cast<unsigned>(done), static_cast<unsigned>(list->items.size())).c_str());
    }
    ImGui::BeginChild("##items");
    std::string section;
    for (size_t i = 0; i < list->items.size(); ++i) {
        const Checklist::Item& item = list->items[i];
        if (item.section != section) form::section((section = item.section).c_str());
        const CheckRecord* now = build.empty() ? nullptr : lastRecord(m_records, item.text, build);
        const CheckRecord* before = now ? now : lastRecord(m_records, item.text, {});
        ImGui::PushID(static_cast<int>(i));
        ImGui::TextWrapped("%s", item.text.c_str());
        const auto answer = [&](const char* result) {
            std::string error;
            if (!addCheckRecord(*list, {{}, build, userName(), result, item.text, m_checkNoteItem == item.text ? m_checkNote : std::string()}, error)) setStatus(trf("Cannot save: %s", said(error).c_str()), true);
            m_checkNote.clear(), m_checkNoteItem.clear();
        };
        ImGui::BeginDisabled(build.empty());
        bool pass = now && now->result == "pass", fail = now && now->result == "fail", skip = now && now->result == "skip";
        if (form::chip(tr("Works"), &pass)) answer("pass");
        ImGui::SameLine();
        if (form::chip(tr("Broken"), &fail)) answer("fail");
        ImGui::SameLine();
        if (form::chip(tr("Skip"), &skip)) answer("skip");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-FLT_MIN);
        std::string note = m_checkNoteItem == item.text ? m_checkNote : std::string();
        const TextEdit typed = inputText("##note", note, tr("note, then press an answer"));
        if (typed.typing) m_checkNote = note, m_checkNoteItem = item.text;
        ImGui::EndDisabled();
        if (before) {
            const char* result = before->result == "pass" ? tr("Works") : before->result == "fail" ? tr("Broken") : tr("Skip");
            std::string line = std::string(result) + ", " + before->who + ", " + before->date;
            if (!now) line += ", " + trf("in %s", before->build.c_str());
            if (!before->note.empty()) line += ": " + before->note;
            ImGui::PushStyleColor(ImGuiCol_Text, now && before->result == "fail" ? mkkit::danger() : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextWrapped("%s", line.c_str());
            ImGui::PopStyleColor();
        }
        ImGui::Spacing();
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::End();
}

void App::drawHistoryPanel() {
    bool* open = m_shell.dock.panel("Build History");
    if (!open) return;
    if (!ImGui::Begin(panelTitle(kIconHistory, "Build History").c_str(), open) || !m_project.valid) {
        ImGui::End();
        return;
    }
    if (ImGui::IsWindowAppearing()) m_detailNote = DetailNote::History;
    if (m_builds.empty()) {
        drawHealth();
        drawCoverage();
        mkkit::emptyState(tr("No results yet. Every run is kept with the build it ran in."));
        ImGui::End();
        return;
    }
    if (mkkit::actionButton(kIconSave, tr("Export Build History..."), {.iconFont = iconFont, .tooltip = tr("One HTML page: what changed in the last build, and every test over the builds")})) exportHistory();
    ImGui::BeginChild("##history");
    drawHealth();
    drawCoverage();
    std::vector<const TestChange*> changes;
    for (const auto& [id, c] : m_changes)
        if ((c.kind != TestChange::Kind::Same || c.slower()) && (c.kind != TestChange::Kind::New || m_builds.size() > 1)) changes.push_back(&c);
    std::stable_sort(changes.begin(), changes.end(), [](const TestChange* a, const TestChange* b) { return a->kind < b->kind; });
    form::section(tr("What changed in the last build"));
    if (changes.empty()) ImGui::TextDisabled("%s", tr("Nothing since the build before"));
    for (const TestChange* c : changes) {
        const bool bad = c->kind == TestChange::Kind::Broke || c->kind == TestChange::Kind::StillFailing;
        const std::string detail = bad && !c->since.empty() ? trf("last passed in %s", c->since.c_str()) : c->slower() ? trf("%.1f s, before %.1f s", c->seconds, c->before) : c->message;
        ImGui::PushID(c->id.c_str());
        if (mkkit::listRow({.id = "change", .name = c->id, .detail = detail, .state = changeLabel(c->kind),
                            .stateColor = bad ? mkkit::danger() : c->kind == TestChange::Kind::Fixed ? mkkit::good() : mkkit::warning(), .picture = {},
                            .selected = m_testsPage && m_testSelected == c->id, .tooltip = c->message.empty() ? nullptr : c->message.c_str()})) {
            m_testSelected = c->id;
            m_testsPage = true;
            m_detailNote = DetailNote::None;
        }
        ImGui::PopID();
    }
    // Every test over the builds, a block per system
    std::vector<std::string> systems;
    for (const BuildRecord& b : m_builds)
        if (std::find(systems.begin(), systems.end(), b.system) == systems.end()) systems.push_back(b.system);
    for (const std::string& system : systems) {
        std::vector<const BuildRecord*> builds;
        std::vector<std::string> ids;
        for (const BuildRecord& b : m_builds) {
            if (b.system != system) continue;
            builds.push_back(&b);
            for (const TestRecord& t : b.tests)
                if (std::find(ids.begin(), ids.end(), t.id) == ids.end()) ids.push_back(t.id);
        }
        std::sort(ids.begin(), ids.end());
        form::section(system.empty() ? tr("All builds") : trf("All builds, %s", system.c_str()).c_str());
        for (const std::string& id : ids) {
            form::label(id.c_str(), nullptr, form::kWide);
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + ImGui::GetStyle().FramePadding.y);
            historyStrip(builds, id);
        }
    }
    ImGui::EndChild();
    ImGui::End();
}

void App::drawHealth() {
    std::string key = m_project.directory + "|" + m_listKey;
    size_t loaded = 0;
    for (const Report& r : m_reports) loaded += r.loaded;
    key += "|" + std::to_string(loaded);
    if (key != m_healthKey) m_healthKey = key, m_health = versionHealth(m_reports);
    if (m_health.empty()) return;
    form::section(tr("Reports by game version"));
    for (const VersionHealth& v : m_health) {
        ImGui::PushID(v.version.c_str());
        const std::string name = v.version.empty() ? std::string(tr("No version")) : v.version;
        std::string detail = trf("%u crash(es) in %u place(s), %u bug report(s), %u desync(s)", static_cast<unsigned>(v.crashes), static_cast<unsigned>(v.places),
                                 static_cast<unsigned>(v.bugs), static_cast<unsigned>(v.desyncs));
        if (v.matches) detail += ", " + trf("%u replay(s)", static_cast<unsigned>(v.matches));
        const std::string state = v.added.empty() ? std::string() : trf("%u new", static_cast<unsigned>(v.added.size()));
        ImGui::TextUnformatted(name.c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("%s", detail.c_str());
        if (!state.empty()) {
            ImGui::SameLine();
            ImGui::TextColored(mkkit::danger(), "%s", state.c_str());
        }
        // The places no older version crashed in: a click shows the report
        for (const size_t i : v.added) {
            if (i >= m_reports.size()) break;
            ImGui::PushID(static_cast<int>(i));
            ImGui::Indent();
            if (ImGui::Selectable(m_reports[i].crashSite.c_str(), !m_testsPage && m_selected == static_cast<int>(i))) {
                m_testsPage = false;
                m_detailNote = DetailNote::None;
                m_shell.dock.show("Detail");
                select(static_cast<int>(i));
            }
            ImGui::Unindent();
            ImGui::PopID();
        }
        ImGui::PopID();
    }
}

// Which lines of the game ran in the last coverage run, the least covered files first
void App::drawCoverage() {
#if defined(_WIN32)
    return; // the Coverage build is clang on Linux and macOS
#else
    if (!m_coverageRead) {
        m_coverageRead = true;
        m_coverage = {};
        readCoverage(m_project, m_coverage);
    }
    form::section(tr("Code coverage"));
    ImGui::BeginDisabled(m_job.running());
    if (mkkit::actionButton(kIconPlay, tr("Measure Coverage"), {.iconFont = iconFont, .tooltip = tr("Builds the game with line counters and runs the scenarios. The first build takes as long as a full one")})) startCoverageRun();
    ImGui::EndDisabled();
    if (m_coverage.files.empty()) return;
    ImGui::SameLine();
    if (mkkit::actionButton(kIconLaunch, tr("Open Report"), {.iconFont = iconFont, .tooltip = tr("Every file with the lines that ran and the ones that didn't")}))
        SDL_OpenURL(("file:///" + mkcontract::joinPath(mkcontract::joinPath(coverageFolder(m_project), "html"), "index.html")).c_str());
    ImGui::TextDisabled("%s", trf("%d%% of the game's lines ran (%u of %u)", static_cast<int>(m_coverage.percent()), m_coverage.hit, m_coverage.lines).c_str());
    for (const FileCoverage& f : m_coverage.files) {
        ImGui::Text("%3d%%", static_cast<int>(f.percent()));
        ImGui::SameLine();
        ImGui::TextUnformatted(f.file.c_str());
    }
#endif
}

void App::drawMute(const TestResult& result) {
    const Muted* quiet = muted(m_testSelected);
    if (quiet) {
        ImGui::PushStyleColor(ImGuiCol_Text, mkkit::warning());
        ImGui::TextWrapped("%s", (quiet->until.empty() ? std::string(tr("Muted: a failure doesn't fail the run")) : trf("Muted until %s: a failure doesn't fail the run", quiet->until.c_str()))
                                     .append(quiet->why.empty() ? std::string() : " (" + quiet->why + ")")
                                     .c_str());
        ImGui::PopStyleColor();
        if (ImGui::SmallButton(tr("Unmute"))) {
            std::string error;
            if (!unmuteTest(m_project, m_testSelected, error)) setStatus(said(error), true);
            m_muted = readMuted(m_project);
        }
        return;
    }
    if (result.state != TestState::Failed && result.state != TestState::Flaky) return;
    if (ImGui::SmallButton(tr("Mute..."))) ImGui::OpenPopup("##mute");
    ImGui::SetItemTooltip("%s", tr("A known failure that shouldn't fail the run while somebody works on it. Written to qa/muted.txt for the whole team"));
    if (!ImGui::BeginPopup("##mute")) return;
    ImGui::Dummy(ImVec2(360.0f * form::dpi(), 0.0f));
    form::label(tr("Why"), tr("Such as the issue's number"));
    ImGui::InputText("##why", m_muteWhy, sizeof(m_muteWhy));
    form::label(tr("Days"), tr("It counts again after that. 0: muted until somebody takes it back"));
    if (ImGui::InputInt("##days", &m_muteDays)) m_muteDays = std::clamp(m_muteDays, 0, 3650);
    if (mkkit::actionButton(kIconAccept, tr("Mute"), {.iconFont = iconFont})) {
        const std::string until = m_muteDays ? dateAfter(nowText(), static_cast<unsigned>(m_muteDays)) : std::string();
        std::string error;
        if (!muteTest(m_project, {m_testSelected, until, m_muteWhy}, error)) setStatus(said(error), true);
        m_muted = readMuted(m_project);
        m_muteWhy[0] = 0;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

} // namespace mkqa::tool
