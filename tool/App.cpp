#include "App.h"

#include "Strings.h"

#include <mkkit/Style.h>
#include <mkkit/Controls.h>
#include <mkkit/CrashNotice.h>
#include <mkkit/List.h>
#include <mkkit/StatusBar.h>
#include <mkkit/Fonts.h>
#include <mkkit/Form.h>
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
#include <utility>

namespace mkqa::tool {
namespace form = mktool::form;
namespace {

constexpr double kScanSeconds = 2.0; // new reports appear while the game runs
constexpr double kBuildCheckSeconds = 5.0;
// Glyphs from engine docs/TOOL_DESIGN.md section 2 (Fluent UI System Icons, names in comments)
constexpr const char* kIconFolderOpen = "\xEF\x90\xAE"; // folder_open show in Explorer
constexpr const char* kIconLaunch = "\xEF\x96\x82";     // open open in its program
constexpr const char* kIconCopy = "\xEF\x8C\xAB";       // copy
constexpr const char* kIconDelete = "\xEF\x8D\x8C";     // delete delete files
constexpr const char* kIconPlay = "\xEF\x98\x85";       // play
constexpr const char* kIconCancel = "\xEF\x8D\xA9"; // dismiss
constexpr const char* kIconStop = "\xEF\x9C\xAA";       // stop
constexpr const char* kIconBug = "\xEE\x88\x86";        // bug: the reports panel
constexpr const char* kIconWarning = "\xEF\xA1\xA9";     // warning: a crash
constexpr const char* kIconBeaker = "\xEF\x87\x97";     // beaker: the tests panel
constexpr const char* kIconSave = "\xEF\x99\xBF";       // save
constexpr const char* kIconAccept = "\xEF\x8A\x94";     // checkmark
constexpr const char* kIconInspector = "\xEE\xA2\xBD";  // panel_right: the detail panel

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

bool contains(const std::string& text, const char* query) { return !*query || lower(text).find(lower(query)) != std::string::npos; }

const char* kindLabel(Kind kind) {
    switch (kind) {
    case Kind::Bug: return tr("Bug report");
    case Kind::Crash: return tr("Crash");
    case Kind::Replay: return tr("Replay");
    }
    return "?";
}

ImVec4 kindColor(Kind kind) {
    switch (kind) {
    case Kind::Bug: return mkkit::warning();
    case Kind::Crash: return mkkit::danger();
    case Kind::Replay: return mkkit::accent();
    }
    return ImVec4(1, 1, 1, 1);
}

// The kind's glyph in its color on a tile; without the icon font a dot
void kindPicture(ImDrawList& draw, ImVec2 min, float size, Kind kind, bool iconFont) {
    const ImU32 color = ImGui::GetColorU32(kindColor(kind));
    draw.AddRectFilled(min, ImVec2(min.x + size, min.y + size), ImGui::GetColorU32(ImGuiCol_FrameBg), 4.0f * form::dpi());
    if (!iconFont) {
        draw.AddCircleFilled(ImVec2(min.x + size * 0.5f, min.y + size * 0.5f), size * 0.15f, color);
        return;
    }
    const char* glyph = kind == Kind::Bug ? kIconBug : kind == Kind::Crash ? kIconWarning : kIconPlay;
    const ImVec2 text = ImGui::CalcTextSize(glyph);
    draw.AddText(ImVec2(min.x + (size - text.x) * 0.5f, min.y + (size - text.y) * 0.5f), color, glyph);
}

std::string listKey(const std::vector<Entry>& entries) {
    std::string key;
    for (const Entry& e : entries) key += e.path + "|" + std::to_string(e.bytes) + "\n";
    return key;
}

std::string sizeText(uint64_t bytes) {
    char s[32];
    if (bytes >= 1024 * 1024) std::snprintf(s, sizeof(s), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    else std::snprintf(s, sizeof(s), "%.0f KB", static_cast<double>(bytes) / 1024.0);
    return s;
}

std::string folderOf(const std::string& path) { return mkcontract::utf8Of(mkcontract::pathOf(path).parent_path()); }

std::string baseName(const std::string& path) { return mkcontract::utf8Of(mkcontract::pathOf(path).stem()); }

} // namespace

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
    const auto playable = [this] { return !m_testsPage && selectedReport() && selectedReport()->recording.valid; };
    const auto scenario = [this] { return m_testsPage && !m_testSelected.empty() && m_testSelected != "mp_test"; };
    const auto idle = [this] {
        const auto it = m_results.find(m_testSelected);
        return it == m_results.end() || it->second.state != ScenarioResult::State::Running;
    };
    const auto list = [this] { return m_listFocused; };
    using namespace mkkit::keys;
    m_shell.setup(&tr, userDir, iconFont, {
        {.name = trn("Reports"), .chord = ImGuiMod_Ctrl | ImGuiKey_1, .run = [this] { m_shell.dock.show("Reports"); },
         .section = trn("View")},
        {.name = trn("Tests"), .chord = ImGuiMod_Ctrl | ImGuiKey_2, .run = [this] { m_selectTests = true; }, .section = trn("View")},
        {.name = trn("Detail"), .run = [this] { m_shell.dock.show("Detail"); }, .section = trn("View")},
        {.name = trn("Refresh"), .chord = kRefresh,
         .run = [this] {
             m_listKey.clear();
             refresh();
             refreshScenarios();
         },
         .section = trn("File")},
        {.name = trn("Open Project Folder..."), .chord = kOpen, .run = [this] { browse(); }, .section = trn("File")},
        {.name = trn("Show Report Folder"), .enabled = [this] { return !m_folder.empty(); }, .run = [this] { showFolder(); },
         .section = trn("File")},
        {.name = trn("Open in Editor"), .chord = ImGuiKey_Enter, .chord2 = ImGuiKey_KeypadEnter, .enabled = playable,
         .run = [this] { openInEditor(*selectedReport()); }, .section = trn("Edit"), .keysApply = list},
        {.name = trn("Save as Scenario"), .enabled = playable, .run = [this] { saveAsScenario(*selectedReport()); }, .section = trn("Edit")},
        {.name = trn("Copy Info"), .enabled = report, .run = [this] { copyInfo(*selectedReport()); }, .section = trn("Edit")},
        {.name = trn("Show File"), .enabled = [report, scenario] { return report() || scenario(); },
         .run = [this] {
             const std::string path = m_testsPage ? m_testSelected : selectedReport()->entry.path;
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
        {.name = trn("Run"), .enabled = [scenario, idle] { return scenario() && idle(); }, .run = [this] { runScenario(m_testSelected, false); },
         .section = trn("Tests")},
        {.name = trn("Run All"), .enabled = [this] { return !m_scenarios.empty(); }, .run = [this] { runAll(); }, .section = trn("Tests")},
        {.name = trn("Stop"), .enabled = [this] { return m_jobs.running(); }, .run = [this] { stopRuns(); }, .section = trn("Tests")},
        {.name = trn("Export Results..."), .enabled = [this] { return hasResults(); }, .run = [this] { exportResults(); }, .section = trn("Tests")},
        {.name = trn("Update Expected"), .enabled = [scenario, idle] { return scenario() && idle(); },
         .run = [this] { runScenario(m_testSelected, true); }, .section = trn("Tests")},
        {.name = trn("Run mp_test"), .enabled = [project, this] { return project() && m_mpRun.empty(); }, .run = [this] { runMpTest(); },
         .section = trn("Tests")},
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
    for (const std::string& f : m_scenarios) {
        const std::string name = baseName(f);
        add(name, tr("Scenario"),
            [this, f] {
                m_selectTests = true;
                m_testSelected = f;
            },
            mkkit::fuzzyScore(name, query));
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

void App::runAll() {
    for (const std::string& f : m_scenarios) runScenario(f, false);
}

void App::stopRuns() {
    m_jobs.clearWaiting();
    m_jobs.stop();
    for (auto& [run, file] : m_scenarioRuns)
        if (m_results[file].state == ScenarioResult::State::Running) m_results[file].state = ScenarioResult::State::NotRun;
    m_scenarioRuns.clear(); // the stopped one still finishes: nobody waits for it
    if (!m_mpRun.empty()) m_mp = {};
    m_mpRun.clear();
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
    m_icons.clear();
    if (m_shot) SDL_DestroyTexture(m_shot);
    m_shot = nullptr;
}

std::string App::title() const {
    return m_project.valid ? "MkQA - " + (m_project.name.empty() ? std::string("MealKitGame") : m_project.name) : "MkQA";
}

void App::browse() {
    SDL_ShowOpenFolderDialog(
        [](void* user, const char* const* list, int) {
            App* app = static_cast<App*>(user);
            std::lock_guard<std::mutex> lock(app->m_dialogMutex);
            if (list && list[0]) app->m_dialogResult = list[0];
        },
        this, window, m_project.valid ? m_project.directory.c_str() : nullptr, false);
}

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
    m_project = p;
    mkcontract::readProject(p.directory, m_info);
    if (m_remember && m_info.valid) mkcontract::addRecentProject(p.directory);
    m_known = mkcontract::knownProjects(20);
    m_folder = gameFolder(m_project.name);
    m_changedSource.clear();
    m_sinceBuildCheck = kBuildCheckSeconds;
    m_file.reset();
    openFile();
    m_listKey.clear();
    m_reports.clear();
    m_same.clear();
    select(-1);
    refresh();
    m_results.clear();
    m_mp = {};
    m_testSelected.clear();
    refreshScenarios();
    return true;
}

void App::refresh() {
    m_sinceScan = 0.0;
    std::vector<Entry> entries = m_folder.empty() ? std::vector<Entry>() : listEntries(m_folder);
    if (m_file) {
        if (mkcontract::pathExists(m_file->path)) {
            const auto same = std::find_if(entries.begin(), entries.end(), [this](const Entry& e) { return mkcontract::sameDirectory(e.path, m_file->path); });
            if (same == entries.end()) entries.insert(entries.begin(), *m_file);
            else m_file->path = same->path; // as the list writes it
        } else {
            m_file.reset(); // deleted
        }
    }
    const std::string key = listKey(entries);
    if (key == m_listKey) return;
    const std::string selectedPath = m_selected >= 0 ? m_reports[static_cast<size_t>(m_selected)].entry.path : std::string();
    m_reports = keepLoaded(entries, m_listKey.empty() ? std::vector<Report>() : std::move(m_reports)); // F5 reads every file again
    m_listKey = key;
    m_same = crashGroups(m_reports);
    std::vector<bool> wasKept;
    std::vector<Entry> toLoad;
    m_byPath.clear();
    for (size_t i = 0; i < m_reports.size(); ++i) {
        wasKept.push_back(m_reports[i].loaded);
        if (!m_reports[i].loaded) toLoad.push_back(m_reports[i].entry);
        m_byPath[m_reports[i].entry.path] = i;
    }
    m_loading = true;
    m_loader.load(std::move(toLoad));
    int index = -1;
    for (size_t i = 0; i < m_reports.size(); ++i) {
        const Entry& e = m_reports[i].entry;
        if ((!selectedPath.empty() && e.path == selectedPath) || (!m_selectName.empty() && e.name == m_selectName)) index = static_cast<int>(i);
    }
    if (m_selectFile && m_file && m_byPath.count(m_file->path)) index = static_cast<int>(m_byPath[m_file->path]);
    m_selectFile = false;
    m_selectName.clear();
    if (index < 0 && !m_reports.empty()) index = 0;
    if (index >= 0 && m_reports[static_cast<size_t>(index)].entry.path == selectedPath && wasKept[static_cast<size_t>(index)]) {
        m_selected = index; // the same report at another place in the list: its screenshot and log filter stay
        return;
    }
    m_selected = -1; // reload the screenshot
    select(index);
}

void App::openFile() {
    if (m_fileArg.empty()) return;
    const std::string arg = std::exchange(m_fileArg, {});
    const std::string path = resolveFile(m_project, arg);
    std::string error = "no such file";
    Entry entry;
    if (!path.empty() && fileEntry(path, entry, error)) m_file = entry, m_selectFile = true;
    else setStatus(trf("Cannot open %s: %s", arg.c_str(), error.c_str()), true);
}

void App::finishLoading() {
    m_loader.wait();
    takeLoaded();
}

void App::takeLoaded() {
    for (Loader::Loaded& loaded : m_loader.takeLoaded()) {
        const auto it = m_byPath.find(loaded.report.entry.path);
        if (it == m_byPath.end() || m_reports[it->second].entry.bytes != loaded.report.entry.bytes) continue; // another project, or the file grew
        Report& r = m_reports[it->second];
        r = std::move(loaded.report); // a broken one stays in the list with its error
        if (!loaded.picked || static_cast<int>(it->second) != m_selected) continue;
        m_shotWaiting = false;
        if (loaded.screenshot && !m_shot) {
            m_shot = SDL_CreateTextureFromSurface(renderer, loaded.screenshot.get());
            m_shotW = static_cast<float>(loaded.screenshot->w);
            m_shotH = static_cast<float>(loaded.screenshot->h);
        }
        if (std::exchange(m_openWhenLoaded, {}) == r.entry.path) openInEditor(r);
    }
    if (!m_loading || m_loader.busy()) return;
    m_loading = false;
    m_same = crashGroups(m_reports);
}

void App::select(int index) {
    if (index == m_selected) return;
    m_selected = index;
    if (m_shot) SDL_DestroyTexture(m_shot);
    m_shot = nullptr;
    m_shotWaiting = false;
    m_openWhenLoaded.clear();
    m_logFilter[0] = 0;
    if (index < 0 || !renderer) return;
    m_shotWaiting = true;
    m_loader.pick(m_reports[static_cast<size_t>(index)].entry);
}

void App::showCrash(const std::string& report) { mkkit::crashNotice(m_notices, "MkQA", report); }

void App::setStatus(const std::string& text, bool error) { m_notices.add(text, error); }

void App::frame(double dt) {
    std::string picked, exported;
    {
        std::lock_guard<std::mutex> lock(m_dialogMutex);
        picked.swap(m_dialogResult);
        exported.swap(m_exportPath);
    }
    if (!exported.empty()) writeResults(exported);
    if (!picked.empty()) useProject(picked);
    m_sinceScan += dt;
    if (m_sinceScan >= kScanSeconds && (m_project.valid || m_file)) {
        refresh();
        refreshScenarios();
    }
    if (m_remember) takeLoaded();
    else finishLoading(); // a --frames run shows the whole list at once
    pollJobs();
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
    drawDetailPanel();
    if (first && !m_selectTests && m_shell.dock.isOpen("Reports")) m_shell.dock.show("Reports");
    if (m_selectTests && !first) { // the dock tabs exist from the second frame on
        m_shell.dock.show("Tests");
        m_selectTests = false;
    }
    drawDeletePopup();
    drawNotices();
}

void App::layoutDocks(unsigned dockspace) {
    const bool reset = m_layoutReset;
    m_layoutDone = true;
    m_layoutReset = false;
    if (!reset && ImGui::DockBuilderGetNode(dockspace) && ImGui::DockBuilderGetNode(dockspace)->IsSplitNode() &&
        ImGui::FindWindowSettingsByID(ImHashStr("###Reports")))
        return; // imgui.ini has a layout
    m_shell.dock.reset(); // a maximized panel goes back into the new layout
    m_shell.dock.openAll();
    ImGui::DockBuilderRemoveNode(dockspace);
    ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspace, ImGui::GetMainViewport()->WorkSize);
    ImGuiID detail = dockspace;
    const ImGuiID list = ImGui::DockBuilderSplitNode(detail, ImGuiDir_Left, 0.4f, nullptr, &detail);
    ImGui::DockBuilderDockWindow("###Reports", list);
    ImGui::DockBuilderDockWindow("###Tests", list);
    ImGui::DockBuilderDockWindow("###Detail", detail);
    ImGui::DockBuilderFinish(dockspace);
}

void App::drawMenu() {
    if (!ImGui::BeginMainMenuBar()) return;
    mkkit::Commands& c = m_shell.commands;
    if (ImGui::BeginMenu(tr("File"))) {
        c.menuItem("Open Project Folder...");
        c.menuItem("Show Report Folder");
        c.menuItem("Refresh");
        ImGui::Separator();
        c.menuItem("Quit");
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("Edit"))) {
        for (const char* name : {"Open in Editor", "Save as Scenario", "Copy Info", "Show File", "Delete", "Search"}) c.menuItem(name);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("Tests"))) {
        for (const char* name : {"Run", "Run All", "Stop", "Update Expected", "Run mp_test", "Export Results..."}) c.menuItem(name);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("View"))) {
        c.menuItem("Command Palette");
        c.menuItem("Keyboard Shortcuts");
        ImGui::Separator();
        m_shell.panelItems({"Reports", "Tests", "Detail"});
        ImGui::Separator();
        c.menuItem("Maximize Panel", m_shell.dock.maximized());
        c.menuItem("Reset layout");
        ImGui::EndMenu();
    }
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
    int failed = 0;
    for (const std::string& f : m_scenarios) {
        const auto it = m_results.find(f);
        failed += it != m_results.end() && it->second.state == ScenarioResult::State::Failed ? 1 : 0;
    }
    mkkit::StatusItem tests;
    if (failed > 0) {
        tests = {.text = trf("%d test(s) failed", failed), .color = mkkit::danger(), .tooltip = tr("Show the next failed test"), .click = [this] {
            const auto at = std::find(m_scenarios.begin(), m_scenarios.end(), m_testSelected);
            const size_t start = at == m_scenarios.end() ? 0 : static_cast<size_t>(at - m_scenarios.begin()) + 1;
            for (size_t i = 0; i < m_scenarios.size(); ++i) {
                const std::string& f = m_scenarios[(start + i) % m_scenarios.size()];
                const auto it = m_results.find(f);
                if (it == m_results.end() || it->second.state != ScenarioResult::State::Failed) continue;
                m_testSelected = f;
                m_selectTests = true;
                return;
            }
        }};
    }
    const Report* r = selectedReport();
    const std::string shownFile = m_testsPage ? (m_testSelected == "mp_test" || m_testSelected.empty() ? std::string() : "tests/" + baseName(m_testSelected) + ".scenario")
                                              : (r ? r->entry.name : std::string());
    mkkit::statusBar({std::move(tests), {.text = shownFile}},
                     {{.text = trf("%d report(s), %d test(s)", static_cast<int>(m_reports.size()), static_cast<int>(m_scenarios.size()))}});
}

std::string App::panelTitle(const char* glyph, const char* name) const {
    return mkkit::panelTitle(iconFont ? glyph : nullptr, tr(name), name);
}

bool App::shown(const Report& r) const {
    const Kind kind = r.entry.kind;
    if ((kind == Kind::Bug && !m_showBug) || (kind == Kind::Crash && !m_showCrash) || (kind == Kind::Replay && !m_showReplay)) return false;
    const std::string haystack = r.entry.name + " " + r.value("note") + " " + r.value("scene") + " " + r.value("gameVersion") + " " +
                                 r.value("engine") + " " + r.value("commit") + " " + r.crashSite;
    if (m_groupCrashes && !m_search[0]) { // a search looks at every report
        const size_t index = static_cast<size_t>(&r - m_reports.data());
        if (m_same[index].newest != index) return false;
    }
    return contains(haystack, m_search);
}

void App::drawReportsPanel() {
    m_reportsVisible = false;
    bool* open = m_shell.dock.panel("Reports"); // nullptr: closed
    if (!open) return;
    const bool visible = ImGui::Begin(panelTitle(kIconBug, "Reports").c_str(), open);
    // The detail panel shows what the visible list has picked; side by side, the one focused last
    m_reportsVisible = visible;
    if (visible && (!m_testsVisible || ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))) m_testsPage = false;
    if (visible) {
        // Kind filters as chips (mkkit/Form.h), not a row of checkboxes
        form::chip(tr("Bug reports"), &m_showBug);
        ImGui::SameLine();
        form::chip(tr("Crashes"), &m_showCrash);
        ImGui::SameLine();
        form::chip(tr("Replays"), &m_showReplay);
        if (std::any_of(m_same.begin(), m_same.end(), [](const CrashGroup& same) { return same.count > 1; })) {
            ImGui::SameLine();
            form::chip(tr("Group crashes"), &m_groupCrashes);
            ImGui::SetItemTooltip("%s", tr("Shows a crash that came several times once, as its newest report"));
        }
        // No refresh button: the list follows the folder by itself (F5 looks again at once)
        ImGui::SameLine(std::max(ImGui::GetCursorPosX(), ImGui::GetWindowContentRegionMax().x - ImGui::GetFrameHeight()));
        if (iconButton(kIconFolderOpen, tr("Show Report Folder"), m_folder.empty() ? nullptr : m_folder.c_str())) showFolder();
        const int count = static_cast<int>(std::count_if(m_reports.begin(), m_reports.end(), [this](const Report& r) { return shown(r); }));
        mkkit::searchField("##search", tr("Search note, scene, version"), m_search, sizeof(m_search),
                           {.shown = count, .total = static_cast<int>(m_reports.size()), .focus = std::exchange(m_focusSearch, false)});
        drawList();
    }
    ImGui::End();
}

void App::drawTestsPanel() {
    m_testsVisible = false;
    bool* open = m_shell.dock.panel("Tests");
    if (!open) return;
    const bool visible = ImGui::Begin(panelTitle(kIconBeaker, "Tests").c_str(), open);
    m_testsVisible = visible;
    if (visible) {
        if (!m_reportsVisible || ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) m_testsPage = true;
        drawTests();
    }
    ImGui::End();
}

void App::drawDetailPanel() {
    bool* open = m_shell.dock.panel("Detail"); // nullptr: closed
    if (!open) return;
    if (ImGui::Begin(panelTitle(kIconInspector, "Detail").c_str(), open)) {
        if (m_testsPage) drawTestDetail();
        else drawDetail();
    }
    ImGui::End();
}

void App::drawNotices() {
    const bool busy = m_jobs.running();
    if (!busy) m_busySince = -1.0;
    else if (m_busySince < 0.0) m_busySince = ImGui::GetTime();
    std::function<void()> progress;
    if (busy)
        progress = [this] {
            const std::size_t left = m_scenarioRuns.size() + (m_mpRun.empty() ? 0 : 1);
            const std::string name = trf("Running tests (%u left)", static_cast<unsigned>(left));
            if (mkkit::jobLine({.name = name.c_str(), .seconds = ImGui::GetTime() - m_busySince, .progress = {}, .waiting = 0, .canStop = m_jobs.canStop(), .stopping = m_jobs.stopping(), .iconFont = iconFont})) stopRuns();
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


void App::drawList() {
    if (m_reports.empty()) {
        mkkit::emptyState(tr("No reports yet. Press F9 in the game to save a bug report; crashes and finished matches show up here too."));
        return;
    }
    if (std::none_of(m_reports.begin(), m_reports.end(), [this](const Report& r) { return shown(r); })) {
        mkkit::noMatches();
        return;
    }
    ImGui::BeginChild("##reports");
    for (size_t i = 0; i < m_reports.size(); ++i) {
        const Report& r = m_reports[i];
        const Kind kind = r.entry.kind;
        if (!shown(r)) continue;
        const std::string when = r.entry.stamp.empty() ? r.entry.name : r.entry.stamp;
        const std::string note = r.value("note");
        std::string detail = when;
        if (r.error.empty() && kind == Kind::Replay)
            detail = trf("%s, %u player(s), %u s", when.c_str(), r.recording.players, r.recording.ticks / std::max(1u, m_project.tickRate));
        else if (r.error.empty() && !r.value("tick").empty()) detail = trf("%s, tick %s", when.c_str(), r.value("tick").c_str());
        const size_t times = m_same[i].newest == i ? m_same[i].count : 1;
        ImGui::PushID(static_cast<int>(i));
        const mkkit::ListRowResult row = mkkit::listRow({.id = "report",
                                                         .name = !note.empty() ? note : !r.crashSite.empty() ? r.crashSite : std::string(kindLabel(kind)),
                                                         .detail = detail,
                                                         .state = !r.error.empty() ? std::string(tr("can't be read")) : times > 1 ? trf("%d times", static_cast<int>(times)) : std::string(),
                                                         .stateColor = mkkit::danger(),
                                                         .picture = [this, kind](ImDrawList& draw, ImVec2 min, float size) { kindPicture(draw, min, size, kind, iconFont); },
                                                         .selected = m_selected == static_cast<int>(i),
                                                         .tooltip = !r.error.empty() ? r.error.c_str() : !r.crashSite.empty() ? r.crashSite.c_str() : nullptr});
        if (row.clicked) select(static_cast<int>(i));
        m_listFocused = m_listFocused || ImGui::IsItemFocused();
        if (row.opened && r.loaded) openInEditor(r);
        else if (row.opened) m_openWhenLoaded = r.entry.path;
        if (ImGui::BeginPopupContextItem("##reportmenu")) {
            select(static_cast<int>(i)); // the commands act on the selected report
            mkkit::Commands& c = m_shell.commands;
            c.menuItem("Open in Editor", false, kIconLaunch);
            c.menuItem("Save as Scenario");
            c.menuItem("Copy Info", false, kIconCopy);
            c.menuItem("Show File", false, kIconFolderOpen);
            ImGui::Separator();
            c.menuItem("Delete", false, kIconDelete);
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
}

void App::drawDetail() {
    if (m_selected < 0 || m_selected >= static_cast<int>(m_reports.size())) {
        mkkit::emptyState(tr("Pick a report to see it here."));
        return;
    }
    const Report& r = m_reports[static_cast<size_t>(m_selected)];
    // Heading: when, large; the kind and size under it in the secondary step
    {
        const mkkit::FontScope title(mkkit::tokens::kSubtitle, true);
        ImGui::TextUnformatted((r.entry.stamp.empty() ? r.entry.name : r.entry.stamp).c_str());
    }
    ImGui::TextColored(kindColor(r.entry.kind), "%s", kindLabel(r.entry.kind));
    ImGui::SameLine();
    ImGui::TextDisabled("%s", sizeText(r.entry.bytes).c_str());
    ImGui::Dummy(ImVec2(0.0f, 4.0f * form::dpi()));

    if (!r.loaded) {
        mkkit::spinner();
        ImGui::SameLine();
        ImGui::TextDisabled("%s", tr("Reading the report..."));
        return;
    }
    const bool playable = r.recording.valid;
    ImGui::BeginDisabled(!playable);
    if (iconButton(kIconLaunch, tr("Open in Editor"), playable ? tr("Plays the recording in the editor and pauses where the report was made")
                                                               : tr("This report has no input recording (made outside a match)"))) openInEditor(r);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!playable);
    if (mkkit::actionButton(kIconSave, tr("Save as Scenario"), {.primary = true, .iconFont = iconFont})) saveAsScenario(r);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", tr("Turns the recording into a scenario test in the project's tests/ folder, with every state value at the report's tick as checks. Keep the checks that show the bug."));
    ImGui::SameLine();
    if (iconButton(kIconCopy, tr("Copy Info"), tr("The report as text, for an issue tracker"))) copyInfo(r);
    ImGui::SameLine();
    if (iconButton(kIconFolderOpen, tr("Show File"), tr("Opens the folder that holds the file"))) SDL_OpenURL(("file:///" + folderOf(r.entry.path)).c_str());
    ImGui::SameLine();
    if (iconButton(kIconDelete, tr("Delete"), tr("Asks first"))) m_confirmDelete = true;

    if (!r.error.empty()) {
        ImGui::TextColored(mkkit::danger(), "%s", trf("Cannot read: %s", r.error.c_str()).c_str());
        return;
    }
    if (!r.value("note").empty()) {
        ImGui::Spacing();
        ImGui::TextWrapped("\"%s\"", r.value("note").c_str());
    }
    if (!r.crashSite.empty()) {
        ImGui::Spacing();
        ImGui::TextWrapped("%s", r.crashSite.c_str());
        const size_t times = m_same[static_cast<size_t>(m_selected)].count;
        if (r.crashKey.empty()) {
            ImGui::TextDisabled("%s", tr("The report doesn't say enough to find the same crash in others"));
        } else if (times > 1) {
            const std::string title = trf("The same crash came %d times", static_cast<int>(times));
            if (ImGui::TreeNodeEx("##same", ImGuiTreeNodeFlags_SpanAvailWidth, "%s", title.c_str())) {
                for (const size_t i : sameCrash(m_reports, static_cast<size_t>(m_selected))) {
                    const Report& other = m_reports[i];
                    const std::string line = (other.entry.stamp.empty() ? other.entry.name : other.entry.stamp) + "  " + other.value("gameVersion") + "  " + other.value("scene");
                    ImGui::PushID(static_cast<int>(i));
                    if (ImGui::Selectable(line.c_str(), static_cast<int>(i) == m_selected)) select(static_cast<int>(i));
                    ImGui::PopID();
                }
                ImGui::TreePop();
            }
        }
    }
    ImGui::Spacing();
    if (ImGui::BeginTable("##info", 2, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingFixedFit)) {
        const auto row = [](const char* key, const std::string& value) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", key);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(value.c_str());
        };
        for (const auto& [k, v] : r.info)
            if (k != "note") row(k.c_str(), v);
        if (r.recording.valid) {
            char seed[32];
            std::snprintf(seed, sizeof(seed), "%llu", static_cast<unsigned long long>(r.recording.seed));
            row(tr("recording"), trf("%u player(s), %u tick(s) (%.1f s), seed %s", r.recording.players, r.recording.ticks,
                                    static_cast<double>(r.recording.ticks) / std::max(1u, m_project.tickRate), seed));
        } else if (r.entry.kind != Kind::Replay) {
            row(tr("recording"), tr("none (made outside a match)"));
        }
        if (r.hasDump) row("crash.dmp", sizeText(r.dumpBytes));
        ImGui::EndTable();
    }

    ImGui::Spacing();
    if (!ImGui::BeginTabBar("##tabs")) return;
    if ((m_shot || (m_shotWaiting && r.hasScreenshot)) && ImGui::BeginTabItem(tr("Screenshot"))) { // there from the start, so it stays the first tab
        const float w = ImGui::GetContentRegionAvail().x;
        const float scale = std::min(1.0f, w / std::max(1.0f, m_shotW));
        if (m_shot) ImGui::Image(reinterpret_cast<ImTextureID>(m_shot), ImVec2(m_shotW * scale, m_shotH * scale));
        else mkkit::spinner();
        ImGui::EndTabItem();
    }
    if (!r.crash.empty() && ImGui::BeginTabItem(tr("Crash"))) {
        ImGui::InputTextMultiline("##crash", const_cast<char*>(r.crash.c_str()), r.crash.size() + 1, ImVec2(-1, -1), ImGuiInputTextFlags_ReadOnly);
        ImGui::EndTabItem();
    }
    if (!r.log.empty() && ImGui::BeginTabItem(tr("Log"))) {
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##logfilter", tr("Filter lines (e.g. WARN, ERROR)"), m_logFilter, sizeof(m_logFilter));
        if (ImGui::BeginChild("##log", ImVec2(0, 0), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar)) {
            size_t start = 0;
            while (start < r.log.size()) {
                size_t end = r.log.find('\n', start);
                if (end == std::string::npos) end = r.log.size();
                const std::string line = r.log.substr(start, end - start);
                start = end + 1;
                if (!contains(line, m_logFilter)) continue;
                if (line.find("ERROR") != std::string::npos) ImGui::TextColored(mkkit::danger(), "%s", line.c_str());
                else if (line.find("WARN") != std::string::npos) ImGui::TextColored(mkkit::warning(), "%s", line.c_str());
                else ImGui::TextUnformatted(line.c_str());
            }
        }
        ImGui::EndChild();
        ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
}

void App::drawDeletePopup() {
    if (m_confirmDelete) {
        ImGui::OpenPopup("##delete");
        m_confirmDelete = false;
    }
    if (!ImGui::BeginPopupModal("##delete", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) return;
    if (m_selected < 0) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    const Entry entry = m_reports[static_cast<size_t>(m_selected)].entry;
    ImGui::TextUnformatted(trf("Delete %s? This can't be undone.", entry.name.c_str()).c_str());
    if (mkkit::actionButton(kIconDelete, tr("Delete"), {.primary = true, .iconFont = iconFont})) {
        std::string error;
        if (removeEntry(entry, error)) setStatus(trf("Deleted %s", entry.name.c_str()), false);
        else setStatus(trf("Cannot delete %s: %s", entry.name.c_str(), error.c_str()), true);
        refresh();
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (mkkit::actionButton(kIconCancel, tr("Cancel"), {.iconFont = iconFont}) || mkkit::cancelPressed()) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void App::openInEditor(const Report& report) {
    if (!report.recording.valid) return;
    const std::string editor = editorExe(m_project.engine);
    if (editor.empty()) {
        setStatus(trf("The editor isn't built in %s (build\\<os>\\Editor\\bin)", m_project.engine.c_str()), true);
        return;
    }
    std::string file, error;
    if (!editorFile(report, file, error)) {
        setStatus(trf("Cannot open %s: %s", report.entry.name.c_str(), error.c_str()), true);
        return;
    }
    const std::vector<std::string> args = editorReplayArgs(editor, m_project, file);
    std::vector<const char*> argv;
    for (const std::string& a : args) argv.push_back(a.c_str());
    argv.push_back(nullptr);
    SDL_Process* process = SDL_CreateProcess(argv.data(), false);
    if (!process) {
        setStatus(trf("Cannot start the editor: %s", SDL_GetError()), true);
        return;
    }
    SDL_DestroyProcess(process); // keeps running
    setStatus(trf("Opened %s in the editor", report.entry.name.c_str()), false);
}

namespace {

const char* stateLabel(ScenarioResult::State state) {
    switch (state) {
    case ScenarioResult::State::NotRun: return tr("not run");
    case ScenarioResult::State::Running: return tr("running");
    case ScenarioResult::State::Passed: return tr("passed");
    case ScenarioResult::State::Failed: return tr("failed");
    }
    return "?";
}

ImVec4 stateColor(ScenarioResult::State state) {
    switch (state) {
    case ScenarioResult::State::Passed: return mkkit::good();
    case ScenarioResult::State::Failed: return mkkit::danger();
    case ScenarioResult::State::Running: return mkkit::warning();
    case ScenarioResult::State::NotRun: break;
    }
    return ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
}

void outputBox(const char* id, const std::string& text) {
    ImGui::InputTextMultiline(id, const_cast<char*>(text.c_str()), text.size() + 1, ImVec2(-1, -1), ImGuiInputTextFlags_ReadOnly);
}

} // namespace

void App::refreshScenarios() { m_scenarios = m_project.valid ? listScenarios(m_project) : std::vector<std::string>(); }

bool App::needBuild(const std::string& exe) {
    if (!exe.empty()) return false;
    setStatus(trf("Build the game first (build.bat in %s): no executables in build\\<os>\\Release\\bin", buildRoot(m_project).c_str()), true);
    return true;
}

std::string App::startRun(std::string label, std::vector<std::string> args, unsigned timeoutSeconds) {
    mkkit::JobSpec spec;
    spec.label = std::move(label);
    spec.args = std::move(args);
    spec.stop = mkkit::StopMode::Kill; // with the games mp_test started
    spec.timeoutSeconds = timeoutSeconds;
    spec.key = "run " + std::to_string(++m_runs); // its own each time: a test can be started again while the stopped run of it still ends
    spec.quiet = true; // the results are on the page
    std::string key = spec.key;
    m_jobs.enqueue(std::move(spec));
    return key;
}

void App::runScenario(const std::string& file, bool updateExpected) {
    const std::string headless = headlessExe(m_project);
    if (needBuild(headless)) return;
    ScenarioResult& r = m_results[file];
    r = {};
    r.state = ScenarioResult::State::Running;
    m_scenarioRuns[startRun(baseName(file), scenarioArgs(headless, file, updateExpected), kScenarioTimeout)] = file;
}

void App::runMpTest() {
    if (needBuild(gameExe(m_project))) return;
    m_mp = {};
    m_mp.line = tr("running...");
    const uint32_t clients = static_cast<uint32_t>(m_mpClients), ticks = static_cast<uint32_t>(m_mpTicks);
    m_mpRun = startRun("mp_test", mpTestArgs(m_project, clients, ticks), mpTestTimeout(clients, ticks));
    m_testSelected = "mp_test";
}

void App::pollJobs() {
    if (!m_jobs.takeFinished()) return;
    if (m_jobs.key() == m_mpRun) {
        m_mp = mpTestResult(m_jobs.output(), m_jobs.exitCode(), m_jobs.seconds(), m_jobs.timedOut() ? m_jobs.timeoutSeconds() : 0);
        m_mpRun.clear();
    } else if (const auto it = m_scenarioRuns.find(m_jobs.key()); it != m_scenarioRuns.end()) {
        m_results[it->second] = scenarioResult(m_jobs.output(), m_jobs.exitCode(), m_jobs.seconds(), m_jobs.timedOut() ? m_jobs.timeoutSeconds() : 0);
        m_scenarioRuns.erase(it);
    }
    m_jobs.startNext();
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
    if (m_jobs.running()) return false;
    return m_mp.done || std::any_of(m_scenarios.begin(), m_scenarios.end(), [this](const std::string& f) {
               const auto it = m_results.find(f);
               return it != m_results.end() && (it->second.state == ScenarioResult::State::Passed || it->second.state == ScenarioResult::State::Failed);
           });
}

void App::exportResults() {
    static const SDL_DialogFileFilter filters[] = {{"JUnit XML", "xml"}};
    const std::string name = mkcontract::joinPath(m_project.directory, "test-results.xml");
    SDL_ShowSaveFileDialog(
        [](void* user, const char* const* list, int) {
            App* app = static_cast<App*>(user);
            std::lock_guard<std::mutex> lock(app->m_dialogMutex);
            if (list && list[0]) app->m_exportPath = list[0];
        },
        this, window, filters, 1, name.c_str());
}

void App::writeResults(std::string path) {
    if (!mkcontract::pathOf(path).has_extension()) path += ".xml";
    std::vector<TestCase> cases;
    for (const std::string& f : m_scenarios) {
        const auto it = m_results.find(f);
        cases.push_back(testCase(f, it == m_results.end() ? ScenarioResult{} : it->second)); // one that didn't run is in the file as skipped
    }
    if (m_mp.done) cases.push_back(testCase(m_mp));
    if (mkcontract::writeFile(path, junitXml(m_project.name.empty() ? "MealKitGame" : m_project.name, cases))) setStatus(trf("Saved the results to %s", path.c_str()), false);
    else setStatus(trf("Cannot write %s", path.c_str()), true);
}

void App::saveAsScenario(const Report& report) {
    if (needBuild(headlessExe(m_project))) return;
    std::string path, error;
    if (!writeScenarioFromReport(report, m_project, path, error)) {
        setStatus(trf("Cannot save the scenario: %s", error.c_str()), true);
        return;
    }
    runScenario(path, true); // writes the checks
    refreshScenarios();
    m_testSelected = path;
    m_selectTests = true;
    setStatus(trf("Saved tests/%s.scenario. Keep the checks that show the bug.", baseName(path).c_str()), false);
}

void App::drawTests() {
    ImGui::BeginDisabled(m_scenarios.empty());
    if (mkkit::actionButton(kIconPlay, tr("Run All"), {.primary = true, .iconFont = iconFont})) runAll();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!m_jobs.running());
    if (mkkit::actionButton(kIconStop, tr("Stop"), {.iconFont = iconFont})) stopRuns();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tr("Stops the running test and cancels the waiting ones"));
    ImGui::SameLine();
    ImGui::BeginDisabled(!hasResults());
    if (iconButton(kIconSave, tr("Export Results..."), tr("Writes the results as a JUnit XML file, which CI services and test tools read"))) exportResults();
    ImGui::EndDisabled();
    unsigned passed = 0, failed = 0;
    for (const std::string& f : m_scenarios) {
        const auto it = m_results.find(f);
        if (it == m_results.end()) continue;
        passed += it->second.state == ScenarioResult::State::Passed;
        failed += it->second.state == ScenarioResult::State::Failed;
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s", trf("%u passed, %u failed", passed, failed).c_str());

    if (!m_changedSource.empty()) {
        const std::filesystem::path changed = mkcontract::pathOf(m_changedSource).lexically_relative(mkcontract::pathOf(m_project.directory));
        const std::string file = changed.empty() || *changed.begin() == ".." ? m_changedSource : mkcontract::utf8Of(changed);
        ImGui::PushStyleColor(ImGuiCol_Text, mkkit::warning());
        ImGui::TextWrapped("%s", trf("The build is older than the code (%s changed): the tests run the old game. Build it again.", file.c_str()).c_str());
        ImGui::PopStyleColor();
    }

    if (m_scenarios.empty()) {
        // In a child as tall as the table, so the mp_test row below stays put
        ImGui::BeginChild("##noscenarios", ImVec2(0, ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() * 4.0f));
        mkkit::emptyState(tr("No scenario tests in tests/. Save one from a report ([Save as Scenario]) or from editor play."));
        ImGui::EndChild();
    } else {
        ImGui::BeginChild("##scenarios", ImVec2(0, ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() * 4.0f));
        for (const std::string& f : m_scenarios) {
            const auto it = m_results.find(f);
            const ScenarioResult::State state = it == m_results.end() ? ScenarioResult::State::NotRun : it->second.state;
            ImGui::PushID(f.c_str());
            const mkkit::ListRowResult row = mkkit::listRow({.id = "scenario", .name = baseName(f), .detail = {}, .state = stateLabel(state), .stateColor = stateColor(state),
                                                             .picture = {}, .selected = m_testSelected == f});
            if (row.clicked) m_testSelected = f;
            if (row.opened) runScenario(f, false);
            if (ImGui::BeginPopupContextItem("##scenariomenu")) {
                m_testSelected = f; // the commands act on the selected scenario
                mkkit::Commands& c = m_shell.commands;
                c.menuItem("Run", false, kIconPlay);
                c.menuItem("Update Expected");
                c.menuItem("Show File", false, kIconFolderOpen);
                ImGui::EndPopup();
            }
            ImGui::PopID();
        }
        ImGui::EndChild();
    }

    form::section(tr("Multiplayer test (mp_test)"));
    // One row where it fits, else the parts go on in the next line
    const float inner = ImGui::GetStyle().ItemInnerSpacing.x;
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6);
    ImGui::InputInt(tr("clients"), &m_mpClients);
    m_mpClients = std::clamp(m_mpClients, 1, 7);
    form::sameLineIfFits(ImGui::GetFontSize() * 7 + inner + ImGui::CalcTextSize(tr("ticks")).x);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7);
    ImGui::InputInt(tr("ticks"), &m_mpTicks, 300);
    m_mpTicks = std::clamp(m_mpTicks, 60, 100000);
    form::sameLineIfFits(ImGui::GetFontSize() * 3 + ImGui::CalcTextSize(tr("Run mp_test")).x + ImGui::GetStyle().FramePadding.x * 2.0f);
    ImGui::BeginDisabled(!m_mpRun.empty());
    if (mkkit::actionButton(kIconPlay, tr("Run mp_test"), {.iconFont = iconFont})) runMpTest();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", tr("Host + clients with bot input on this PC, headless: passes when every peer has the same state hash"));
    if (!m_mp.line.empty()) {
        const ScenarioResult::State state = !m_mpRun.empty() ? ScenarioResult::State::Running
                                            : m_mp.passed ? ScenarioResult::State::Passed
                                                          : ScenarioResult::State::Failed;
        ImGui::PushStyleColor(ImGuiCol_Text, stateColor(state));
        if (ImGui::Selectable(m_mp.line.c_str(), m_testSelected == "mp_test")) m_testSelected = "mp_test";
        ImGui::PopStyleColor();
    }
}

void App::drawTestDetail() {
    if (m_testSelected == "mp_test") {
        ImGui::TextUnformatted(m_mp.line.c_str());
        outputBox("##mpout", m_mp.output);
        return;
    }
    if (m_testSelected.empty()) {
        mkkit::emptyState(tr("Pick a scenario. Double-click runs it."));
        return;
    }
    const std::string f = m_testSelected;
    const auto it = m_results.find(f);
    const ScenarioResult r = it == m_results.end() ? ScenarioResult{} : it->second;
    ImGui::TextUnformatted(baseName(f).c_str());
    ImGui::SameLine();
    ImGui::TextColored(stateColor(r.state), "%s", stateLabel(r.state));
    if (r.state == ScenarioResult::State::Passed || r.state == ScenarioResult::State::Failed) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", trf("%u check(s), %u failed", r.checks, r.failed).c_str());
    }
    ImGui::BeginDisabled(r.state == ScenarioResult::State::Running);
    if (mkkit::actionButton(kIconPlay, tr("Run"), {.iconFont = iconFont})) runScenario(f, false);
    ImGui::SameLine();
    if (iconButton(kIconAccept, tr("Update Expected"), tr("Rewrites the == values in the file with the current results (when the rules changed on purpose)"))) runScenario(f, true);
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (iconButton(kIconFolderOpen, tr("Show File"), tr("Opens the folder that holds the file"))) SDL_OpenURL(("file:///" + folderOf(f)).c_str());
    for (const std::string& line : r.failures) ImGui::TextColored(mkkit::danger(), "%s", line.c_str());
    if (!ImGui::BeginTabBar("##testtabs")) return;
    if (ImGui::BeginTabItem(tr("File"))) {
        std::string text;
        mkcontract::readFile(f, text);
        outputBox("##file", text);
        ImGui::EndTabItem();
    }
    if (!r.output.empty() && ImGui::BeginTabItem(tr("Output"))) {
        outputBox("##out", r.output);
        ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
}

} // namespace mkqa::tool
