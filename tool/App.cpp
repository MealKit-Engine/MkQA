#include "App.h"

#include "AppParts.h"

#include <mkkit/Style.h>
#include <mkkit/Controls.h>
#include <mkkit/CrashNotice.h>
#include <mkkit/StatusBar.h>
#include <mkkit/Fonts.h>
#include <mkkit/Status.h>
#include <mkkit/FuzzyMatch.h>
#include <mkkit/Language.h>

#include <mkcontract/Files.h>
#include <mkcontract/User.h>

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h> // DockBuilder

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <utility>

namespace mkqa::tool {
namespace {

constexpr double kScanSeconds = 2.0; // new reports appear while the game runs

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

int growText(ImGuiInputTextCallbackData* data) {
    if (data->EventFlag != ImGuiInputTextFlags_CallbackResize) return 0;
    std::string* text = static_cast<std::string*>(data->UserData);
    text->resize(static_cast<size_t>(data->BufTextLen));
    data->Buf = text->data();
    return 0;
}

TextEdit textEdit(bool entered) { return {ImGui::IsItemActive(), entered || ImGui::IsItemDeactivatedAfterEdit()}; }

} // namespace

bool contains(const std::string& text, const char* query) { return !*query || lower(text).find(lower(query)) != std::string::npos; }
std::string folderOf(const std::string& path) { return mkcontract::utf8Of(mkcontract::pathOf(path).parent_path()); }
std::string baseName(const std::string& path) { return mkcontract::utf8Of(mkcontract::pathOf(path).stem()); }

void outputBox(const char* id, const std::string& text, float height) {
    ImGui::InputTextMultiline(id, const_cast<char*>(text.c_str()), text.size() + 1, ImVec2(-1, height), ImGuiInputTextFlags_ReadOnly);
}

TextEdit inputText(const char* id, std::string& text, const char* hint, ImGuiInputTextFlags flags) {
    const bool entered = ImGui::InputTextWithHint(id, hint ? hint : "", text.data(), text.capacity() + 1,
                                                  flags | ImGuiInputTextFlags_CallbackResize | ImGuiInputTextFlags_EnterReturnsTrue, growText, &text);
    return textEdit(entered);
}

TextEdit inputLines(const char* id, std::string& text, ImVec2 size) {
    ImGui::InputTextMultiline(id, text.data(), text.capacity() + 1, size, ImGuiInputTextFlags_CallbackResize, growText, &text);
    return textEdit(false);
}

bool App::iconButton(const char* glyph, const char* name, const char* about) {
    const bool clicked = mkkit::iconButton(glyph, name, {.iconFont = iconFont, .detail = about});
    // Every icon action has a second way in: a right-click item with its name (TOOL_DESIGN section 1)
    bool picked = false;
    if (ImGui::BeginPopupContextItem()) {
        picked = ImGui::MenuItem(iconFont ? (std::string(glyph) + "  " + name).c_str() : name);
        ImGui::EndPopup();
    }
    return clicked || picked;
}


void App::buildCommands(const std::string& userDir) {
    const auto project = [this] { return m_project.valid; };
    const auto report = [this] { return !m_testsPage && selectedReport(); };
    const auto opens = [this] { return !m_testsPage && selectedReport() && playable(*selectedReport()); };
    const auto recorded = [this] { return !m_testsPage && selectedReport() && selectedReport()->recording.valid; };
    const auto test = [this] { return m_testsPage && selectedTest(); };
    const auto isKind = [this, test](TestKind kind) { return test() && selectedTest()->kind == kind; };
    const auto idle = [this] {
        const auto it = m_results.find(m_testSelected);
        return it == m_results.end() || it->second.state != TestState::Running;
    };
    const auto list = [this] { return m_listFocused; };
    using namespace mkkit::keys;
    m_shell.help = {.page = "manual/game_code.html", .section = "tests-in-mkqa",
                    .panels = {{"Reports", "manual/multiplayer.html#reports-as-a-team"}, {"Detail", "manual/multiplayer.html#reports-as-a-team"}},
                    .about = "MkQA " MKQA_VERSION};
    m_shell.setup(&tr, userDir, iconFont, {
        {.name = trn("Reports"), .chord = ImGuiMod_Ctrl | ImGuiKey_1, .run = [this] { m_shell.dock.show("Reports"); },
         .section = trn("View")},
        {.name = trn("Tests"), .chord = ImGuiMod_Ctrl | ImGuiKey_2, .run = [this] { m_selectTests = true; }, .section = trn("View")},
        {.name = trn("Checklists"), .chord = ImGuiMod_Ctrl | ImGuiKey_3, .run = [this] { m_shell.dock.show("Checklists"); }, .section = trn("View")},
        {.name = trn("Build History"), .chord = ImGuiMod_Ctrl | ImGuiKey_4, .run = [this] { m_shell.dock.show("Build History"); }, .section = trn("View")},
        {.name = trn("Detail"), .run = [this] { m_shell.dock.show("Detail"); }, .section = trn("View")},
        {.name = trn("Refresh"), .chord = kRefresh,
         .run = [this] {
             m_listKey.clear();
             m_sinceShared = 1e9;
             m_itemsKey.clear();
             refresh();
             refreshTests();
             refreshHistory();
         },
         .section = trn("File")},
        {.name = trn("Open Project Folder..."), .chord = kOpen, .run = [this] { browse(); }, .section = trn("File")},
        {.name = trn("Show Report Folder"), .enabled = [this] { return !m_folder.empty(); }, .run = [this] { showFolder(); },
         .section = trn("File")},
        {.name = trn("Shared Report Folder..."), .enabled = project,
         .run = [this] { m_pickShared.openFolder(window, m_settings.sharedReports.empty() ? m_project.directory : m_settings.sharedReports); }, .section = trn("File")},
        {.name = trn("Open in Editor"), .chord = ImGuiKey_Enter, .chord2 = ImGuiKey_KeypadEnter, .enabled = opens,
         .run = [this] { openInEditor(*selectedReport()); }, .section = trn("Edit"), .keysApply = list},
        {.name = trn("Open at Tick"), .enabled = [this, opens] { return opens() && m_opensAtTick && m_openTickOf == selectedReport()->entry.path; },
         .run = [this] { openInEditor(*selectedReport(), static_cast<uint32_t>(std::max(1, m_openTick))); }, .section = trn("Edit")},
        {.name = trn("Save as Scenario"), .enabled = recorded, .run = [this] { saveAsScenario(*selectedReport()); }, .section = trn("Edit")},
        {.name = trn("Copy Info"), .enabled = report, .run = [this] { copyInfo(*selectedReport()); }, .section = trn("Edit")},
        {.name = trn("Report as Issue..."), .enabled = report, .run = [this] { startIssue(*selectedReport()); }, .section = trn("Edit")},
        {.name = trn("Attach File..."), .enabled = report,
         .run = [this] {
             m_attachTo = selectedReport()->entry.path;
             m_attach.openFiles(window, {});
         },
         .section = trn("Edit")},
        {.name = trn("Send to Shared Folder"),
         .enabled = [report, this] { return report() && selectedReport()->entry.from.empty() && !m_settings.sharedReports.empty(); },
         .run = [this] { share(*selectedReport()); }, .section = trn("Edit")},
        {.name = trn("Open Dump in Debugger"), .enabled = [report, this] { return report() && selectedReport()->hasDump; },
         .run = [this] { openDump(*selectedReport()); }, .section = trn("Edit")},
        {.name = trn("Undo Test Change"), .chord = kUndo, .enabled = [test, this] { return test() && !m_scenario.undo.empty(); },
         .run = [this] { stepScenario(true); }, .section = trn("Edit")},
        {.name = trn("Redo Test Change"), .chord = kRedo, .enabled = [test, this] { return test() && !m_scenario.redo.empty(); },
         .run = [this] { stepScenario(false); }, .section = trn("Edit")},
        {.name = trn("Show File"), .enabled = [report, test] { return report() || test(); },
         .run = [this] {
             const std::string path = m_testsPage ? selectedTest()->file : selectedReport()->entry.path;
             SDL_OpenURL(("file:///" + folderOf(path)).c_str());
         },
         .section = trn("Edit")},
        {.name = trn("Delete"), .chord = kDelete, .enabled = report, .run = [this] { m_confirmDelete = true; }, .section = trn("Edit"),
         .keysApply = list},
        {.name = trn("Search"), .chord = kFind,
         .run = [this] {
             m_shell.dock.show("Reports");
             m_focusSearch = true;
         },
         .section = trn("Edit"), .flags = mkkit::kWhileTyping},
        {.name = trn("Reset layout"), .run = [this] { m_layoutReset = true; }, .section = trn("View")},
        {.name = trn("Quit"), .run = [this] { m_quit = true; }, .section = trn("File")},
        {.name = trn("Run"), .enabled = [test, idle] { return test() && idle(); }, .run = [this] { runSelected(); }, .section = trn("Tests")},
        {.name = trn("Run All"), .enabled = [this] { return !shownTests().empty(); }, .run = [this] { run(shownTests()); }, .section = trn("Tests")},
        {.name = trn("Stop"), .enabled = [this] { return m_runner.left() > 0; }, .run = [this] { stopRuns(); }, .section = trn("Tests")},
        {.name = trn("Export Results..."), .enabled = [this] { return hasResults(); }, .run = [this] { exportResults(); }, .section = trn("Tests")},
        {.name = trn("Export Build History..."), .enabled = [this] { return !m_builds.empty(); }, .run = [this] { exportHistory(); }, .section = trn("Tests")},
        {.name = trn("Update Expected"), .enabled = [isKind, idle] { return isKind(TestKind::Scenario) && idle(); }, .run = [this] { updateExpected(selectedTest()->file); },
         .section = trn("Tests")},
        {.name = trn("Approve Picture"), .enabled = [this, isKind, idle] { return isKind(TestKind::Picture) && idle() && mkcontract::pathExists(shotPicture(m_project, m_testSelected)); },
         .run = [this] { approvePictures({*selectedTest()}); }, .section = trn("Tests")},
        {.name = trn("Approve All New Pictures"), .enabled = [this] { return m_runner.left() == 0 && !unapproved().empty(); }, .run = [this] { approvePictures(unapproved()); }, .section = trn("Tests")},
        {.name = trn("Accept as Usual"), .enabled = [this, isKind, idle] { return isKind(TestKind::Performance) && idle() && !perfSeries(m_builds, m_testSelected).empty(); },
         .run = [this] { acceptNumbers(*selectedTest()); }, .section = trn("Tests")},
        {.name = trn("Run with Random Input"), .enabled = project, .run = [this] { runRandom(); }, .section = trn("Tests")},
        {.name = trn("Run mp_test"), .enabled = project, .run = [this] { runMpTest(); }, .section = trn("Tests")},
    });
    m_shell.shortcuts.sections = {trn("File"), trn("Edit"), trn("Tests"), trn("View")};
}

void App::paletteItems(const char* query, const mkkit::Palette::Add& add) {
    for (size_t i = 0; i < m_reports.size(); ++i) {
        const Report& r = m_reports[i];
        const std::string label = r.value("note").empty() ? r.entry.name : r.entry.name + "  " + r.value("note");
        add(label, kindLabel(r.entry.kind),
            [this, i] {
                m_shell.dock.show("Reports");
                select(static_cast<int>(i));
            },
            mkkit::fuzzyScore(label, query));
    }
    for (const TestItem& item : m_items) {
        const std::string id = item.id;
        add(id, testKindLabel(item.kind),
            [this, id] {
                m_selectTests = true;
                m_testSelected = id;
            },
            mkkit::fuzzyScore(id, query));
    }
    for (const mkcontract::ProjectInfo& p : m_known) {
        const std::string directory = p.directory;
        if (p.valid) add(p.name, tr("Project"), [this, directory] { useProject(directory); }, mkkit::fuzzyScore(p.name, query));
    }
}

const Report* App::selectedReport() const {
    return m_selected >= 0 && m_selected < static_cast<int>(m_reports.size()) ? &m_reports[static_cast<size_t>(m_selected)] : nullptr;
}

void App::showFolder() {
    if (!m_folder.empty()) SDL_OpenURL(("file:///" + m_folder).c_str());
}

void App::copyInfo(const Report& report) {
    SDL_SetClipboardText(report.summaryText().c_str());
    setStatus(tr("Copied the report info. Paste it into the issue."), false);
}

void App::init(const std::string& project, const std::string& select, const std::string& file, const std::string& userDir) {
    buildCommands(userDir);
    mkkit::loadLanguage();
    if (!languageOverride.empty()) setLanguage(languageOverride);
    m_selectName = select;
    m_fileArg = file;
    m_remember = !userDir.empty();
    m_icons.setRenderer(renderer);
    m_picker.icon = [this](const mkcontract::ProjectInfo& p) { return m_icons.get(p); };
    m_picker.iconFont = iconFont;
    m_picker.self = "MkQA";
    m_picker.launch = [this](const std::string& name, const std::vector<std::string>& args) {
        std::string error;
        if (!mkkit::launch(args, error)) setStatus(trf("Cannot start %s: %s", name.c_str(), error.c_str()), true);
    };
    m_known = mkcontract::knownProjects(20);
    if (!project.empty()) {
        useProject(project);
        return;
    }
    for (const std::string& f : mkcontract::recentProjects()) { // the game worked on last
        Project p;
        if (readProject(f, p) && useProject(f)) return;
    }
    openFile(); // a report given with --file shows without a project too: a tool's crash report belongs to none
    if (m_file) refresh();
}

void App::shutdown() {
    stopRuns();
    m_job.stop(); // a search also removes its copy of the repository
    m_icons.clear();
    if (m_shot) SDL_DestroyTexture(m_shot);
    m_shot = nullptr;
    dropPictures();
}

std::string App::title() const {
    return m_project.valid ? "MkQA - " + (m_project.name.empty() ? std::string("MealKitGame") : m_project.name) : "MkQA";
}

void App::browse() { m_openProject.openFolder(window, m_project.valid ? m_project.directory : std::string()); }

void App::takePick(mkkit::ProjectPick pick) {
    if (pick == mkkit::ProjectPick::Browse) browse();
    if (pick == mkkit::ProjectPick::Open) useProject(std::string(m_picker.directory()));
}

bool App::useProject(const std::string& directory) {
    Project p;
    if (!readProject(directory, p)) {
        setStatus(trf("%s has no mealkit.project", directory.c_str()), true);
        return false;
    }
    stopRuns(); // the other project's tests
    m_job.stop();
    m_afterBuild.clear();
    m_buildLog.reset();
    m_showBuildLog = false;
    m_offerBuild.clear();
    m_bisectTest.clear(), m_bisectOutput.clear();
    m_coverageRead = false;
    m_project = p;
    m_scenes.project = p.directory, m_scenes.extensions = {".scene"}, m_scenes.iconFont = iconFont;
    mkcontract::readProject(p.directory, m_info);
    if (m_remember && m_info.valid) mkcontract::addRecentProject(p.directory);
    m_known = mkcontract::knownProjects(20);
    m_folder = gameFolder(m_project.name);
    m_settings = readQaSettings(m_project);
    m_jobs = static_cast<int>(m_settings.jobs), m_retries = static_cast<int>(m_settings.retries);
    m_loader.setSymbols(symbolSource(buildRoot(m_project), m_settings.symbols));
    m_opensAtTick = opensAtTick(m_project);
    m_openTickOf.clear();
    dropPictures();
    m_changedSource.clear();
    m_sinceBuildCheck = 1e9;
    m_file.reset();
    openFile();
    m_listKey.clear();
    m_reports.clear();
    m_same.clear();
    m_triage.clear();
    m_decided.clear();
    m_sharedEntries.clear();
    m_sinceShared = 1e9;
    m_scanned = false;
    m_dropScan = m_scan.valid();
    m_issue.open = false;
    select(-1);
    refresh();
    m_results.clear();
    m_kept.clear();
    m_others.clear();
    m_finished.clear();
    m_updating.clear();
    m_testSelected.clear();
    m_testFilter.clear();
    m_scenario = {};
    m_fields = {};
    m_checklist.clear();
    m_itemsKey.clear();
    refreshTests();
    refreshHistory();
    return true;
}

void App::showCrash(const std::string& report) { mkkit::crashNotice(m_notices, "MkQA", report); }

void App::setStatus(const std::string& text, bool error) { m_notices.add(text, error); }

void App::frame(double dt) {
    for (mkkit::FileDialog* dialog : {&m_openProject, &m_pickShared, &m_attach, &m_saveResults, &m_saveHistory})
        if (const std::string problem = dialog->takeProblem(); !problem.empty()) setStatus(problem, true);
    std::string file;
    if (m_saveHistory.take(file)) writeHistory(file);
    if (m_attach.take(file)) {
        std::string error;
        const auto it = m_byPath.find(m_attachTo);
        if (it == m_byPath.end() || !attachFile(m_reports[it->second].entry, file, error))
            setStatus(trf("Cannot attach %s: %s", file.c_str(), error.c_str()), true);
    }
    if (m_pickShared.take(file) && m_project.valid) {
        if (!setSharedReports(m_project, file)) setStatus(trf("Cannot write %s", qaFolder(m_project).c_str()), true);
        m_settings = readQaSettings(m_project);
        m_sinceShared = 1e9;
        refresh();
    }
    if (m_saveResults.take(file)) writeResults(file);
    if (m_openProject.take(file)) useProject(file);
    m_sinceScan += dt;
    if (m_sinceScan >= kScanSeconds && (m_project.valid || m_file)) {
        refresh();
        refreshTests();
    }
    m_sinceShared += dt;
    takeScan();
    if (m_remember) takeLoaded();
    else finishLoading(); // a --frames run shows the whole list at once
    pollRuns();
    pollJob();
    takeRecording();
    checkBuild(dt);
    if (languageOverride.empty()) mkkit::followLanguage(); // MkManager or another Mk tool changed the suite language
    m_shell.frame([this](const char* query, const mkkit::Palette::Add& add) { paletteItems(query, add); });
    m_listFocused = false;

    drawMenu();
    if (!m_project.valid && !m_file) {
        drawStart();
        drawNotices();
        return;
    }
    drawStatusBar(); // before the dock space: it takes its height off the work area
    const ImGuiID dockspace = m_shell.dock.overViewport(0, ImGuiDockNodeFlags_PassthruCentralNode);
    const bool first = !m_layoutDone;
    if (first || m_layoutReset) layoutDocks(dockspace);
    drawReportsPanel();
    drawTestsPanel();
    drawChecklistsPanel();
    drawHistoryPanel();
    drawDetailPanel();
    if (first && !m_selectTests && m_shell.dock.isOpen("Reports")) m_shell.dock.show("Reports");
    if (m_selectTests && !first) { // the dock tabs exist from the second frame on
        m_shell.dock.show("Tests");
        m_selectTests = false;
    }
    drawDeletePopup();
    drawBuildOffer();
    drawBuildLog();
    drawIssuePopup();
    drawNotices();
}

void App::layoutDocks(unsigned dockspace) {
    const bool reset = m_layoutReset;
    m_layoutDone = true;
    m_layoutReset = false;
    if (!reset && ImGui::DockBuilderGetNode(dockspace) && ImGui::DockBuilderGetNode(dockspace)->IsSplitNode() &&
        ImGui::FindWindowSettingsByID(ImHashStr("###Reports"))) { // imgui.ini has a layout
        // One of an older MkQA doesn't know the newer panels: beside the reports, instead of floating somewhere
        const ImGuiID beside = ImGui::FindWindowSettingsByID(ImHashStr("###Reports"))->DockId;
        for (const char* panel : {"###Checklists", "###Build History"})
            if (beside && !ImGui::FindWindowSettingsByID(ImHashStr(panel))) ImGui::DockBuilderDockWindow(panel, beside);
        return;
    }
    m_shell.dock.reset(); // a maximized panel goes back into the new layout
    m_shell.dock.openAll();
    ImGui::DockBuilderRemoveNode(dockspace);
    ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspace, ImGui::GetMainViewport()->WorkSize);
    ImGuiID detail = dockspace;
    const ImGuiID list = ImGui::DockBuilderSplitNode(detail, ImGuiDir_Left, 0.4f, nullptr, &detail);
    ImGui::DockBuilderDockWindow("###Reports", list);
    ImGui::DockBuilderDockWindow("###Tests", list);
    ImGui::DockBuilderDockWindow("###Checklists", list);
    ImGui::DockBuilderDockWindow("###Build History", list);
    ImGui::DockBuilderDockWindow("###Detail", detail);
    ImGui::DockBuilderFinish(dockspace);
}

void App::drawMenu() {
    if (!ImGui::BeginMainMenuBar()) return;
    mkkit::Commands& c = m_shell.commands;
    if (ImGui::BeginMenu(tr("File"))) {
        c.menuItem("Open Project Folder...");
        c.menuItem("Show Report Folder");
        c.menuItem("Shared Report Folder...");
        c.menuItem("Refresh");
        ImGui::Separator();
        c.menuItem("Quit");
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("Edit"))) {
        for (const char* name : {"Undo Test Change", "Redo Test Change", "Open in Editor", "Open at Tick", "Open Dump in Debugger", "Save as Scenario", "Report as Issue...", "Copy Info", "Attach File...",
                                 "Send to Shared Folder", "Show File", "Delete", "Search"}) c.menuItem(name);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("Tests"))) {
        for (const char* name : {"Run", "Run All", "Stop", "Update Expected", "Approve Picture", "Approve All New Pictures", "Accept as Usual", "Run with Random Input", "Run mp_test", "Export Results...", "Export Build History..."}) c.menuItem(name);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("View"))) {
        c.menuItem("Command Palette");
        c.menuItem("Keyboard Shortcuts");
        ImGui::Separator();
        m_shell.panelItems({"Reports", "Tests", "Checklists", "Build History", "Detail"});
        ImGui::Separator();
        c.menuItem("Maximize Panel", m_shell.dock.maximized());
        c.menuItem("Reset layout");
        ImGui::Separator();
        m_shell.viewItems();
        ImGui::EndMenu();
    }
    m_shell.helpMenu();
    if (m_project.valid) takePick(m_picker.menu(m_info, ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x));
    drawLanguageButton();
    ImGui::EndMainMenuBar();
}

void App::drawStart() {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    if (ImGui::Begin("##startscreen", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoMove |
                                                    ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus))
        takePick(m_picker.startScreen("MkQA", tr("See a game's bug reports, crashes and replays, and run its tests. Open a project to start.")));
    ImGui::End();
}

void App::drawStatusBar() {
    std::vector<std::string> failed;
    for (const TestItem& item : m_items)
        if (const auto it = m_results.find(item.id); it != m_results.end() && it->second.state == TestState::Failed && !muted(item.id)) failed.push_back(item.id);
    for (const std::string& id : m_others)
        if (m_results[id].state == TestState::Failed && !muted(id)) failed.push_back(id);
    mkkit::StatusItem tests;
    if (!failed.empty()) {
        tests = {.text = trf("%d test(s) failed", static_cast<int>(failed.size())), .color = mkkit::danger(), .tooltip = tr("Show the next failed test"), .click = [this, failed] {
            const auto at = std::find(failed.begin(), failed.end(), m_testSelected);
            m_testSelected = at == failed.end() || at + 1 == failed.end() ? failed.front() : *(at + 1);
            m_selectTests = true;
        }};
    }
    const Report* r = selectedReport();
    const std::string shownFile = m_testsPage ? (selectedTest() ? pathFrom(m_project.directory, selectedTest()->file) : std::string())
                                              : (r ? r->entry.name : std::string());
    mkkit::statusBar({std::move(tests), {.text = shownFile}},
                     {{.text = trf("%d report(s), %d test(s)", static_cast<int>(m_reports.size()), static_cast<int>(m_items.size()))}});
}

std::string App::panelTitle(const char* glyph, const char* name) const {
    return mkkit::panelTitle(iconFont ? glyph : nullptr, tr(name), name);
}

void App::drawDetailPanel() {
    bool* open = m_shell.dock.panel("Detail"); // nullptr: closed
    if (!open) return;
    if (ImGui::Begin(panelTitle(kIconInspector, "Detail").c_str(), open)) {
        if (m_detailNote == DetailNote::Checklists) mkkit::emptyState(tr("Answer each item on the left: Works, Broken or Skip. An answer is kept for the build."));
        else if (m_detailNote == DetailNote::History) mkkit::emptyState(tr("Pick a changed test or a new crash on the left to see it here."));
        else if (m_testsPage) drawTestDetail();
        else drawDetail();
    }
    ImGui::End();
}

void App::drawNotices() {
    const size_t left = m_runner.left();
    if (!left) m_busySince = -1.0;
    else if (m_busySince < 0.0) m_busySince = ImGui::GetTime();
    std::function<void()> progress;
    if (m_job.running())
        progress = [this] {
            if (mkkit::jobLine({.name = m_job.label().c_str(), .seconds = m_job.seconds(), .progress = m_job.progress(), .waiting = 0, .canStop = m_job.canStop(), .stopping = m_job.stopping(), .iconFont = iconFont})) m_job.stop();
        };
    else if (left)
        progress = [this, left] {
            const std::string name = trf("Running tests (%u left)", static_cast<unsigned>(left));
            if (mkkit::jobLine({.name = name.c_str(), .seconds = ImGui::GetTime() - m_busySince, .progress = {}, .waiting = 0, .canStop = true, .stopping = false, .iconFont = iconFont})) stopRuns();
        };
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float gap = 12.0f * form::dpi();
    m_notices.drawToast(ImVec2(vp->WorkPos.x + vp->WorkSize.x - gap, vp->WorkPos.y + vp->WorkSize.y - gap), iconFont, progress);
}

void App::drawLanguageButton() {
    const mkkit::LanguagePick pick = mkkit::languageButton(iconFont, tr("Language"));
    if (pick == mkkit::LanguagePick::None) return;
    languageOverride.clear();
    if (pick == mkkit::LanguagePick::NotSaved) setStatus(trf("Cannot save the language to %s", mkcontract::userPath(mkcontract::kEditorSettings).c_str()), true);
}


} // namespace mkqa::tool
