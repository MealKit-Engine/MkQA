#include "App.h"

#include "Strings.h"

#include <mkkit/Style.h>
#include <mkkit/Controls.h>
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
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <utility>

namespace mkqa::tool {
namespace form = mktool::form;
namespace {

constexpr double kScanSeconds = 2.0; // new reports appear while the game runs
// Glyphs from engine docs/TOOL_DESIGN.md section 2 (Fluent UI System Icons, names in comments)
constexpr const char* kIconRefresh = "\xEF\x84\xBD";    // arrow_clockwise
constexpr const char* kIconFolderOpen = "\xEF\x90\xAE"; // folder_open show in Explorer
constexpr const char* kIconLaunch = "\xEF\x96\x82";     // open open in its program
constexpr const char* kIconCopy = "\xEF\x8C\xAB";       // copy
constexpr const char* kIconDelete = "\xEF\x8D\x8C";     // delete delete files
constexpr const char* kIconPlay = "\xEF\x98\x85";       // play
constexpr const char* kIconCancel = "\xEF\x8D\xA9"; // dismiss
constexpr const char* kIconStop = "\xEF\x9C\xAA";       // stop
constexpr const char* kIconBug = "\xEE\x88\x86";        // bug: the reports panel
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

bool App::iconButton(const char* glyph, const char* name) {
    const bool clicked = mkkit::iconButton(glyph, name, {.iconFont = iconFont});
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
        {.name = trn("Reports"), .chord = ImGuiMod_Ctrl | ImGuiKey_1, .run = [] { ImGui::SetWindowFocus("###Reports"); },
         .section = trn("View")},
        {.name = trn("Tests"), .chord = ImGuiMod_Ctrl | ImGuiKey_2, .run = [this] { m_selectTests = true; }, .section = trn("View")},
        {.name = trn("Refresh"), .chord = kRefresh,
         .run = [this] {
             m_listKey.clear();
             refresh();
             refreshScenarios();
         },
         .section = trn("File")},
        {.name = trn("Open Folder"), .chord = kOpen, .enabled = [this] { return !m_folder.empty(); }, .run = [this] { showFolder(); },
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
             ImGui::SetWindowFocus("###Reports");
             m_focusSearch = true;
         },
         .section = trn("Edit"), .flags = mkkit::kWhileTyping},
        {.name = trn("Reset layout"), .run = [this] { m_layoutReset = true; }, .section = trn("View")},
        {.name = trn("Quit"), .run = [this] { m_quit = true; }, .section = trn("File")},
        {.name = trn("Run"), .enabled = [scenario, idle] { return scenario() && idle(); }, .run = [this] { runScenario(m_testSelected, false); },
         .section = trn("Tests")},
        {.name = trn("Run All"), .enabled = [this] { return !m_scenarios.empty(); }, .run = [this] { runAll(); }, .section = trn("Tests")},
        {.name = trn("Stop"), .enabled = [this] { return m_runner.busy(); }, .run = [this] { stopRuns(); }, .section = trn("Tests")},
        {.name = trn("Update Expected"), .enabled = [scenario, idle] { return scenario() && idle(); },
         .run = [this] { runScenario(m_testSelected, true); }, .section = trn("Tests")},
        {.name = trn("Run mp_test"), .enabled = [project, this] { return project() && m_mpJob == 0; }, .run = [this] { runMpTest(); },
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
                ImGui::SetWindowFocus("###Reports");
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
    for (const Project& p : m_projects) {
        const std::string name = p.name.empty() ? std::string("MealKitGame") : p.name;
        const std::string directory = p.directory;
        add(name, tr("Game"), [this, directory] { useProject(directory); }, mkkit::fuzzyScore(name, query));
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
    m_runner.cancelPending();
    for (auto& [id, file] : m_scenarioJobs)
        if (m_results[file].state == ScenarioResult::State::Running) m_results[file].state = ScenarioResult::State::NotRun;
}

void App::init(const std::string& project, const std::string& select, const std::string& userDir) {
    buildCommands(userDir);
    mkkit::loadLanguage();
    if (!languageOverride.empty()) setLanguage(languageOverride);
    m_selectName = select;
    std::vector<std::string> folders;
    if (!project.empty()) folders.push_back(project);
    for (const std::string& f : mkcontract::recentProjects()) folders.push_back(f);
    for (const std::string& f : folders) {
        Project p;
        if (!readProject(f, p)) continue;
        bool seen = false;
        for (const Project& q : m_projects) seen = seen || mkcontract::sameDirectory(q.directory, p.directory);
        if (!seen) m_projects.push_back(p);
    }
    if (!m_projects.empty()) useProject(m_projects[0].directory);
    else if (!project.empty()) setStatus(trf("%s has no mealkit.project", project.c_str()), true);
}

void App::shutdown() {
    if (m_shot) SDL_DestroyTexture(m_shot);
    m_shot = nullptr;
}

std::string App::title() const {
    return m_project.valid ? "MkQA - " + (m_project.name.empty() ? std::string("MealKitGame") : m_project.name) : "MkQA";
}

void App::useProject(const std::string& directory) {
    for (const Project& p : m_projects)
        if (mkcontract::sameDirectory(p.directory, directory)) m_project = p;
    m_folder = gameFolder(m_project.name);
    m_listKey.clear();
    m_reports.clear();
    select(-1);
    refresh();
    m_results.clear();
    m_mp = {};
    m_testSelected.clear();
    refreshScenarios();
}

void App::refresh() {
    m_sinceScan = 0.0;
    const std::vector<Entry> entries = listEntries(m_folder);
    const std::string key = listKey(entries);
    if (key == m_listKey) return;
    m_listKey = key;
    const std::string selectedPath = m_selected >= 0 ? m_reports[static_cast<size_t>(m_selected)].entry.path : std::string();
    m_reports.clear();
    for (const Entry& e : entries) {
        Report r;
        loadReport(e, r); // a broken one stays in the list with its error
        m_reports.push_back(std::move(r));
    }
    int index = -1;
    for (size_t i = 0; i < m_reports.size(); ++i) {
        const Entry& e = m_reports[i].entry;
        if ((!selectedPath.empty() && e.path == selectedPath) || (!m_selectName.empty() && e.name == m_selectName)) index = static_cast<int>(i);
    }
    m_selectName.clear();
    if (index < 0 && !m_reports.empty()) index = 0;
    m_selected = -1; // reload the screenshot
    select(index);
}

void App::select(int index) {
    if (index == m_selected) return;
    m_selected = index;
    if (m_shot) SDL_DestroyTexture(m_shot);
    m_shot = nullptr;
    m_logFilter[0] = 0;
    if (index < 0 || !renderer) return;
    const Report& r = m_reports[static_cast<size_t>(index)];
    if (r.screenshot.empty()) return;
    SDL_IOStream* io = SDL_IOFromConstMem(r.screenshot.data(), r.screenshot.size());
    if (SDL_Surface* surface = io ? SDL_LoadPNG_IO(io, true) : nullptr) {
        m_shot = SDL_CreateTextureFromSurface(renderer, surface);
        m_shotW = static_cast<float>(surface->w);
        m_shotH = static_cast<float>(surface->h);
        SDL_DestroySurface(surface);
    }
}

void App::setStatus(const std::string& text, bool error) { m_notices.add(text, error); }

void App::frame(double dt) {
    m_sinceScan += dt;
    if (m_sinceScan >= kScanSeconds && m_project.valid) {
        refresh();
        refreshScenarios();
    }
    pollJobs();
    if (languageOverride.empty()) mkkit::followLanguage(); // MealKit Manager or another Mk tool changed the suite language
    m_shell.frame([this](const char* query, const mkkit::Palette::Add& add) { paletteItems(query, add); });
    m_listFocused = false;

    drawMenu();
    const ImGuiID dockspace = ImGui::DockSpaceOverViewport(0, nullptr, ImGuiDockNodeFlags_PassthruCentralNode);
    const bool first = !m_layoutDone;
    if (first || m_layoutReset) layoutDocks(dockspace);
    drawReportsPanel();
    drawTestsPanel();
    drawDetailPanel();
    if (first && !m_selectTests) ImGui::SetWindowFocus("###Reports");
    if (m_selectTests && !first) { // the dock tabs exist from the second frame on
        ImGui::SetWindowFocus("###Tests");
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
        c.menuItem("Open Folder");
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
        for (const char* name : {"Run", "Run All", "Stop", "Update Expected", "Run mp_test"}) c.menuItem(name);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("View"))) {
        c.menuItem("Command Palette");
        c.menuItem("Keyboard Shortcuts");
        ImGui::Separator();
        c.menuItem("Reports", !m_testsPage);
        c.menuItem("Tests", m_testsPage);
        c.menuItem("Reset layout");
        ImGui::EndMenu();
    }
    ImGui::Dummy(ImVec2(ImGui::GetFontSize(), 0.0f));
    ImGui::SameLine();
    drawGamePicker();
    drawLanguageButton();
    ImGui::EndMainMenuBar();
}

void App::drawGamePicker() {
    ImGui::TextDisabled("%s", tr("Game"));
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 16);
    const std::string current = m_project.valid ? (m_project.name.empty() ? std::string("MealKitGame") : m_project.name) : tr("(no project)");
    if (ImGui::BeginCombo("##game", current.c_str())) {
        for (const Project& p : m_projects) {
            const std::string label = (p.name.empty() ? std::string("MealKitGame") : p.name) + "  " + p.directory;
            if (ImGui::Selectable(label.c_str(), mkcontract::sameDirectory(p.directory, m_project.directory))) useProject(p.directory);
        }
        if (m_projects.empty()) ImGui::TextDisabled("%s", tr("No recent projects. Open a project in the editor first."));
        ImGui::EndCombo();
    }
    if (iconButton(kIconRefresh, tr("Refresh"))) m_shell.commands.run("Refresh");
    if (iconButton(kIconFolderOpen, tr("Open Folder"))) showFolder();
    if (!m_folder.empty()) ImGui::SetItemTooltip("%s\n%s", tr("Open Folder"), m_folder.c_str());
}

std::string App::panelTitle(const char* glyph, const char* name) const {
    return mkkit::panelTitle(iconFont ? glyph : nullptr, tr(name), name);
}

bool App::shown(const Report& r) const {
    const Kind kind = r.entry.kind;
    if ((kind == Kind::Bug && !m_showBug) || (kind == Kind::Crash && !m_showCrash) || (kind == Kind::Replay && !m_showReplay)) return false;
    const std::string haystack = r.entry.name + " " + r.value("note") + " " + r.value("scene") + " " + r.value("gameVersion") + " " +
                                 r.value("engine") + " " + r.value("commit");
    return contains(haystack, m_search);
}

void App::drawReportsPanel() {
    const bool visible = ImGui::Begin(panelTitle(kIconBug, "Reports").c_str());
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
        const int count = static_cast<int>(std::count_if(m_reports.begin(), m_reports.end(), [this](const Report& r) { return shown(r); }));
        mkkit::searchField("##search", tr("Search note, scene, version"), m_search, sizeof(m_search),
                           {.shown = count, .total = static_cast<int>(m_reports.size()), .focus = std::exchange(m_focusSearch, false)});
        drawList();
    }
    ImGui::End();
}

void App::drawTestsPanel() {
    const std::string title = panelTitle(kIconBeaker, "Tests");
    const bool visible = ImGui::Begin(title.c_str());
    m_testsVisible = visible;
    if (visible) {
        if (!m_reportsVisible || ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) m_testsPage = true;
        drawTests();
    }
    ImGui::End();
}

void App::drawDetailPanel() {
    if (ImGui::Begin(panelTitle(kIconInspector, "Detail").c_str())) {
        if (m_testsPage) drawTestDetail();
        else drawDetail();
    }
    ImGui::End();
}

void App::drawNotices() {
    const bool busy = m_runner.busy();
    if (!busy) m_busySince = -1.0;
    else if (m_busySince < 0.0) m_busySince = ImGui::GetTime();
    std::function<void()> progress;
    if (busy)
        progress = [this] {
            const std::size_t left = m_scenarioJobs.size() + (m_mpJob != 0 ? 1 : 0);
            mkkit::jobLine(trf("Running tests (%u left)", static_cast<unsigned>(left)).c_str(), ImGui::GetTime() - m_busySince);
        };
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float gap = 12.0f * form::dpi();
    m_notices.drawToast(ImVec2(vp->WorkPos.x + vp->WorkSize.x - gap, vp->WorkPos.y + vp->WorkSize.y - gap), iconFont, progress);
}

void App::emptyList(const char* sentence) { mkkit::emptyState(sentence); }

void App::drawLanguageButton() {
    const mkkit::LanguagePick pick = mkkit::languageButton(iconFont, tr("Language"));
    if (pick == mkkit::LanguagePick::None) return;
    languageOverride.clear();
    if (pick == mkkit::LanguagePick::NotSaved) setStatus(trf("Cannot save the language to %s", mkcontract::userPath(mkcontract::kEditorSettings).c_str()), true);
}


void App::drawList() {
    if (!m_project.valid) {
        emptyList(tr("Pick a game. MkQA lists the projects you opened in the editor."));
        return;
    }
    if (m_reports.empty()) {
        emptyList(tr("No reports yet. Press F9 in the game to save a bug report; crashes and finished matches show up here too."));
        return;
    }
    if (std::none_of(m_reports.begin(), m_reports.end(), [this](const Report& r) { return shown(r); })) {
        mkkit::noMatches();
        return;
    }
    if (!ImGui::BeginTable("##reports", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerH)) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(tr("When"), ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 8.5f);
    ImGui::TableSetupColumn(tr("Kind"), ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 5.5f);
    ImGui::TableSetupColumn(tr("Note"), ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableHeadersRow();
    for (size_t i = 0; i < m_reports.size(); ++i) {
        const Report& r = m_reports[i];
        const Kind kind = r.entry.kind;
        if (!shown(r)) continue;
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::PushID(static_cast<int>(i));
        const std::string when = r.entry.stamp.empty() ? r.entry.name : r.entry.stamp;
        if (ImGui::Selectable(when.c_str(), m_selected == static_cast<int>(i), ImGuiSelectableFlags_SpanAllColumns))
            select(static_cast<int>(i));
        m_listFocused = m_listFocused || ImGui::IsItemFocused();
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) openInEditor(r);
        if (ImGui::BeginPopupContextItem()) {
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
        ImGui::TableNextColumn();
        ImGui::TextColored(kindColor(kind), "%s", kindLabel(kind));
        ImGui::TableNextColumn();
        if (!r.error.empty()) ImGui::TextColored(mkkit::danger(), "%s", r.error.c_str());
        else if (kind == Kind::Replay)
            ImGui::TextDisabled("%s", trf("%u player(s), %u s", r.recording.players, r.recording.ticks / std::max(1u, m_project.tickRate)).c_str());
        else if (!r.value("note").empty()) ImGui::TextUnformatted(r.value("note").c_str());
        else ImGui::TextDisabled("%s", trf("tick %s", r.value("tick").c_str()).c_str());
    }
    ImGui::EndTable();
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

    const bool playable = r.recording.valid;
    ImGui::BeginDisabled(!playable);
    if (iconButton(kIconLaunch, tr("Open in Editor"))) openInEditor(r);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", playable ? tr("Plays the recording in the editor and pauses where the report was made")
                                         : tr("This report has no input recording (made outside a match)"));
    ImGui::SameLine();
    ImGui::BeginDisabled(!playable);
    if (mkkit::actionButton(kIconSave, tr("Save as Scenario"), {.primary = true, .iconFont = iconFont})) saveAsScenario(r);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", tr("Turns the recording into a scenario test in the project's tests/ folder, with every state value at the report's tick as checks. Keep the checks that show the bug."));
    ImGui::SameLine();
    if (mkkit::actionButton(kIconCopy, tr("Copy Info"), {.iconFont = iconFont})) copyInfo(r);
    ImGui::SameLine();
    if (mkkit::actionButton(kIconFolderOpen, tr("Show File"), {.iconFont = iconFont})) SDL_OpenURL(("file:///" + folderOf(r.entry.path)).c_str());
    ImGui::SameLine();
    if (mkkit::actionButton(kIconDelete, tr("Delete"), {.iconFont = iconFont})) m_confirmDelete = true;

    if (!r.error.empty()) {
        ImGui::TextColored(mkkit::danger(), "%s", trf("Cannot read: %s", r.error.c_str()).c_str());
        return;
    }
    if (!r.value("note").empty()) {
        ImGui::Spacing();
        ImGui::TextWrapped("\"%s\"", r.value("note").c_str());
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
    if (m_shot && ImGui::BeginTabItem(tr("Screenshot"))) {
        const float w = ImGui::GetContentRegionAvail().x;
        const float scale = std::min(1.0f, w / std::max(1.0f, m_shotW));
        ImGui::Image(reinterpret_cast<ImTextureID>(m_shot), ImVec2(m_shotW * scale, m_shotH * scale));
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
    const std::vector<std::string> args = editorReplayArgs(editor, m_project, report.entry.path);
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

void App::runScenario(const std::string& file, bool updateExpected) {
    const std::string headless = headlessExe(m_project);
    if (needBuild(headless)) return;
    ScenarioResult& r = m_results[file];
    r = {};
    r.state = ScenarioResult::State::Running;
    m_scenarioJobs[m_runner.add(scenarioArgs(headless, file, updateExpected))] = file;
}

void App::runMpTest() {
    if (needBuild(gameExe(m_project))) return;
    m_mp = {};
    m_mp.line = tr("running...");
    m_mpJob = m_runner.add(mpTestArgs(m_project, static_cast<uint32_t>(m_mpClients), static_cast<uint32_t>(m_mpTicks)));
    m_testSelected = "mp_test";
}

void App::pollJobs() {
    for (Runner::Job& job : m_runner.takeFinished()) {
        if (job.id == m_mpJob) {
            m_mp = parseMpTestOutput(job.output, job.exitCode);
            m_mpJob = 0;
            continue;
        }
        const auto it = m_scenarioJobs.find(job.id);
        if (it == m_scenarioJobs.end()) continue;
        m_results[it->second] = parseScenarioOutput(job.output, job.exitCode);
        m_scenarioJobs.erase(it);
    }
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
    if (!m_project.valid) {
        emptyList(tr("Pick a game. MkQA lists the projects you opened in the editor."));
        return;
    }
    ImGui::BeginDisabled(m_scenarios.empty());
    if (mkkit::actionButton(kIconPlay, tr("Run All"), {.primary = true, .iconFont = iconFont})) runAll();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!m_runner.busy());
    if (mkkit::actionButton(kIconStop, tr("Stop"), {.iconFont = iconFont})) stopRuns();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tr("Cancels the waiting runs (the running one finishes)"));
    unsigned passed = 0, failed = 0;
    for (const std::string& f : m_scenarios) {
        const auto it = m_results.find(f);
        if (it == m_results.end()) continue;
        passed += it->second.state == ScenarioResult::State::Passed;
        failed += it->second.state == ScenarioResult::State::Failed;
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s", trf("%u passed, %u failed", passed, failed).c_str());

    if (m_scenarios.empty()) {
        // In a child as tall as the table, so the mp_test row below stays put
        ImGui::BeginChild("##noscenarios", ImVec2(0, ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() * 4.0f));
        mkkit::emptyState(tr("No scenario tests in tests/. Save one from a report ([Save as Scenario]) or from editor play."));
        ImGui::EndChild();
    } else if (ImGui::BeginTable("##scenarios", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerH,
                               ImVec2(0, ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() * 4.0f))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(tr("Scenario"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(tr("Result"), ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 7.0f);
        ImGui::TableHeadersRow();
        for (const std::string& f : m_scenarios) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::PushID(f.c_str());
            if (ImGui::Selectable(baseName(f).c_str(), m_testSelected == f, ImGuiSelectableFlags_SpanAllColumns)) m_testSelected = f;
            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) runScenario(f, false);
            if (ImGui::BeginPopupContextItem()) {
                m_testSelected = f; // the commands act on the selected scenario
                mkkit::Commands& c = m_shell.commands;
                c.menuItem("Run", false, kIconPlay);
                c.menuItem("Update Expected");
                c.menuItem("Show File", false, kIconFolderOpen);
                ImGui::EndPopup();
            }
            ImGui::PopID();
            ImGui::TableNextColumn();
            const auto it = m_results.find(f);
            const ScenarioResult::State state = it == m_results.end() ? ScenarioResult::State::NotRun : it->second.state;
            ImGui::TextColored(stateColor(state), "%s", stateLabel(state));
        }
        ImGui::EndTable();
    }

    form::section(tr("Multiplayer test (mp_test)"));
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6);
    ImGui::InputInt(tr("clients"), &m_mpClients);
    m_mpClients = std::clamp(m_mpClients, 1, 7);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7);
    ImGui::InputInt(tr("ticks"), &m_mpTicks, 300);
    m_mpTicks = std::clamp(m_mpTicks, 60, 100000);
    ImGui::SameLine();
    ImGui::BeginDisabled(m_mpJob != 0);
    if (mkkit::actionButton(kIconPlay, tr("Run mp_test"), {.iconFont = iconFont})) runMpTest();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", tr("Host + clients with bot input on this PC, headless: passes when every peer has the same state hash"));
    if (!m_mp.line.empty()) {
        const ScenarioResult::State state = m_mpJob != 0 ? ScenarioResult::State::Running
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
    if (mkkit::actionButton(kIconAccept, tr("Update Expected"), {.iconFont = iconFont})) runScenario(f, true);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", tr("Rewrites the == values in the file with the current results (when the rules changed on purpose)"));
    ImGui::SameLine();
    if (mkkit::actionButton(kIconFolderOpen, tr("Show File"), {.iconFont = iconFont})) SDL_OpenURL(("file:///" + folderOf(f)).c_str());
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
