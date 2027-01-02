#include "App.h"
#include "AppParts.h"

#include <mkkit/Controls.h>
#include <mkkit/Fonts.h>
#include <mkkit/Jobs.h>
#include <mkkit/List.h>
#include <mkkit/Status.h>
#include <mkkit/Style.h>

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <utility>

// The reports: the list, the picked one, what people decided about it, issues and the shared folder
namespace mkqa::tool {
namespace {

constexpr double kSharedScanSeconds = 30.0;

ImVec4 kindColor(Kind kind) {
    switch (kind) {
    case Kind::Bug: return mkkit::warning();
    case Kind::Crash: return mkkit::danger();
    case Kind::Replay: return mkkit::accent();
    case Kind::Desync: return mkkit::danger();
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
    const char* glyph = kind == Kind::Bug ? kIconBug : kind == Kind::Crash ? kIconWarning : kind == Kind::Desync ? kIconCompare : kIconPlay;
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


const char* statusLabel(Status status) {
    switch (status) {
    case Status::New: return tr("New");
    case Status::Open: return tr("Open");
    case Status::Fixed: return tr("Fixed");
    case Status::Closed: return tr("Closed");
    }
    return "?";
}

bool onPath(const char* program) {
#if defined(_WIN32)
    constexpr char separator = ';';
    const std::string file = std::string(program) + ".exe";
#else
    constexpr char separator = ':';
    const std::string file = program;
#endif
    const char* value = SDL_getenv("PATH");
    const std::string path = value ? value : "";
    for (size_t at = 0; at < path.size();) {
        const size_t end = std::min(path.find(separator, at), path.size());
        if (end > at && mkcontract::pathExists(mkcontract::joinPath(path.substr(at, end - at), file))) return true;
        at = end + 1;
    }
    return false;
}

} // namespace

const char* kindLabel(Kind kind) {
    switch (kind) {
    case Kind::Bug: return tr("Bug report");
    case Kind::Crash: return tr("Crash");
    case Kind::Replay: return tr("Replay");
    case Kind::Desync: return tr("Desync");
    }
    return "?";
}

void App::refresh() {
    m_sinceScan = 0.0;
    if (m_scan.valid()) { // one look at a time
        m_rescan = true;
        return;
    }
    const bool shared = m_sinceShared >= kSharedScanSeconds;
    if (shared) m_sinceShared = 0.0;
    std::unordered_map<std::string, Triage> known;
    for (size_t i = 0; i < m_triage.size(); ++i) known[m_reports[i].entry.path] = m_triage[i];
    m_scan = std::async(std::launch::async, [project = m_project.directory, folder = m_folder, file = m_file, sharedFolder = m_settings.sharedReports, shared, others = m_sharedEntries,
                                             known = std::move(known)]() mutable {
        Scan scan;
        scan.project = project;
        scan.shared = shared ? listShared(sharedFolder) : std::move(others);
        std::vector<Entry> own = folder.empty() ? std::vector<Entry>() : listEntries(folder, project);
        scan.entries = scan.shared.empty() ? std::move(own) : mergeEntries(std::move(own), scan.shared, userAtPc());
        std::vector<Entry> all = scan.entries;
        if (file) all.push_back(*file);
        for (const Entry& e : all) {
            const auto it = known.find(e.path);
            if (e.from.empty() || shared || it == known.end()) scan.triage[e.path] = readTriage(e);
            else scan.triage[e.path] = std::move(it->second); // a share may be slow: its files with its folders
        }
        return scan;
    });
}

void App::takeScan() {
    if (m_remember ? !isReady(m_scan) : !m_scan.valid()) return; // a --frames run waits for it
    Scan scan = m_scan.get();
    if (!std::exchange(m_dropScan, false)) applyScan(std::move(scan));
    if (std::exchange(m_rescan, false)) refresh();
}

void App::decide() {
    m_decided.clear();
    for (size_t i = 0; i < m_reports.size(); ++i) m_decided.push_back(groupTriage(m_reports, m_triage, i));
}

void App::applyScan(Scan scan) {
    if (scan.project != m_project.directory) return;
    m_scanned = true;
    m_sharedEntries = std::move(scan.shared);
    std::vector<Entry> entries = std::move(scan.entries);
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
    std::vector<Triage> triage;
    for (const Entry& e : entries) {
        const auto it = scan.triage.find(e.path);
        triage.push_back(it == scan.triage.end() ? Triage{} : std::move(it->second));
    }
    if (key == m_listKey) {
        const bool same = std::equal(triage.begin(), triage.end(), m_triage.begin(), m_triage.end(), [](const Triage& a, const Triage& b) { return a.changed == b.changed && a.status == b.status && a.note == b.note && a.owner == b.owner && a.fixedIn == b.fixedIn && a.issue == b.issue; });
        m_triage = std::move(triage);
        if (!same) decide();
        return;
    }
    const std::string selectedPath = m_selected >= 0 ? m_reports[static_cast<size_t>(m_selected)].entry.path : std::string();
    m_reports = keepLoaded(entries, m_listKey.empty() ? std::vector<Report>() : std::move(m_reports)); // F5 reads every file again
    m_listKey = key;
    m_same = crashGroups(m_reports);
    m_triage = std::move(triage);
    decide();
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
    else setStatus(trf("Cannot open %s: %s", arg.c_str(), said(error).c_str()), true);
}

void App::finishLoading() {
    while (m_scan.valid()) {
        m_scan.wait();
        Scan scan = m_scan.get();
        if (!std::exchange(m_dropScan, false)) applyScan(std::move(scan));
        if (std::exchange(m_rescan, false)) refresh();
    }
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
    decide(); // which reports are the same crash shows once they are read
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

bool App::shown(const Report& r) const {
    const Kind kind = r.entry.kind;
    if ((kind == Kind::Bug && !m_showBug) || (kind == Kind::Crash && !m_showCrash) || (kind == Kind::Replay && !m_showReplay) || (kind == Kind::Desync && !m_showDesync)) return false;
    const std::string haystack = r.entry.name + " " + r.value("note") + " " + r.value("scene") + " " + r.value("gameVersion") + " " +
                                 r.value("engine") + " " + r.value("commit") + " " + r.crashSite + " " + r.desyncSite + " " + r.entry.from;
    const size_t index = static_cast<size_t>(&r - m_reports.data());
    const GroupTriage& decided = m_decided[index];
    const Triage& triage = m_triage[decided.from];
    if (!m_showDone && triage.done() && !decided.cameBack) return false;
    if (m_groupCrashes && !m_search[0]) { // a search looks at every report
        if (m_same[index].newest != index) return false;
    }
    return contains(haystack + " " + triage.owner + " " + triage.note + " " + triage.issue, m_search);
}

void App::drawReportsPanel() {
    m_reportsVisible = false;
    bool* open = m_shell.dock.panel("Reports"); // nullptr: closed
    if (!open) return;
    const bool visible = ImGui::Begin(panelTitle(kIconBug, "Reports").c_str(), open);
    // The detail panel shows what the visible list has picked; side by side, the one focused last
    m_reportsVisible = visible;
    if (visible && (!m_testsVisible || ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))) m_testsPage = false;
    if (visible && (ImGui::IsWindowAppearing() || ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))) m_detailNote = DetailNote::None;
    if (visible) {
        // Kind filters as chips (mkkit/Form.h), not a row of checkboxes
        form::chip(tr("Bug reports"), &m_showBug);
        ImGui::SameLine();
        form::chip(tr("Crashes"), &m_showCrash);
        ImGui::SameLine();
        form::chip(tr("Replays"), &m_showReplay);
        if (std::any_of(m_reports.begin(), m_reports.end(), [](const Report& r) { return r.entry.kind == Kind::Desync; })) {
            ImGui::SameLine();
            form::chip(tr("Desyncs"), &m_showDesync);
        }
        if (std::any_of(m_same.begin(), m_same.end(), [](const CrashGroup& same) { return same.count > 1; })) {
            ImGui::SameLine();
            form::chip(tr("Group crashes"), &m_groupCrashes);
            ImGui::SetItemTooltip("%s", tr("Shows a crash that came several times once, as its newest report"));
        }
        if (std::any_of(m_triage.begin(), m_triage.end(), [](const Triage& t) { return t.done(); })) {
            ImGui::SameLine();
            form::chip(tr("Done"), &m_showDone);
            ImGui::SetItemTooltip("%s", tr("Shows the reports that are fixed or closed too"));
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

void App::drawList() {
    if (!m_scanned) {
        mkkit::spinner();
        return;
    }
    if (m_reports.empty()) {
        std::function<void()> tests; // a new project has tests before it has reports
        if (!m_items.empty())
            tests = [this] {
                if (mkkit::actionButton(kIconBeaker, tr("Show Tests"), {.iconFont = iconFont})) m_selectTests = true;
            };
        mkkit::emptyState(tr("No reports yet. Press F9 in the game to save a bug report; crashes and finished matches show up here too."), tests);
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
        if (kind == Kind::Desync && r.loaded && r.error.empty()) detail = trf("%s, dumps of %u player(s)", when.c_str(), static_cast<unsigned>(r.dumps.size()));
        if (!r.entry.from.empty() && r.entry.from != "?") detail += ", " + r.entry.from;
        const GroupTriage& decided = m_decided[i];
        const Triage& triage = m_triage[decided.from];
        const size_t times = m_same[i].newest == i ? m_same[i].count : 1;
        // On the right what needs a look most: it can't be read, it came back, how it stands, how often it came
        std::string state;
        ImVec4 stateColor = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
        if (!r.error.empty()) state = tr("can't be read"), stateColor = mkkit::danger();
        else if (decided.cameBack) state = tr("came back"), stateColor = mkkit::danger();
        else if (triage.status == Status::Fixed) state = triage.fixedIn.empty() ? std::string(tr("fixed")) : trf("fixed in %s", triage.fixedIn.c_str()), stateColor = mkkit::good();
        else if (triage.status == Status::Closed) state = tr("closed");
        else if (times > 1) state = trf("%d times", static_cast<int>(times)), stateColor = mkkit::danger();
        if (!triage.done() && !triage.owner.empty()) state += (state.empty() ? "" : ", ") + triage.owner;
        ImGui::PushID(static_cast<int>(i));
        const std::string unread = said(r.error);
        const mkkit::ListRowResult row = mkkit::listRow({.id = "report",
                                                         .name = !note.empty() ? note : !r.crashSite.empty() ? r.crashSite : !r.desyncSite.empty() ? r.desyncSite : std::string(kindLabel(kind)),
                                                         .detail = detail,
                                                         .state = state,
                                                         .stateColor = stateColor,
                                                         .picture = [this, kind](ImDrawList& draw, ImVec2 min, float size) { kindPicture(draw, min, size, kind, iconFont); },
                                                         .selected = m_selected == static_cast<int>(i),
                                                         .tooltip = !r.error.empty() ? unread.c_str() : !r.crashSite.empty() ? r.crashSite.c_str() : nullptr});
        if (row.clicked) select(static_cast<int>(i));
        m_listFocused = m_listFocused || ImGui::IsItemFocused();
        if (row.opened && r.loaded) openInEditor(r);
        else if (row.opened) m_openWhenLoaded = r.entry.path;
        if (ImGui::BeginPopupContextItem("##reportmenu")) {
            select(static_cast<int>(i)); // the commands act on the selected report
            mkkit::Commands& c = m_shell.commands;
            c.menuItem("Open in Editor", false, kIconLaunch);
            c.menuItem("Open at Tick");
            c.menuItem("Save as Scenario");
            c.menuItem("Copy Info", false, kIconCopy);
            c.menuItem("Show File", false, kIconFolderOpen);
            c.menuItem("Report as Issue...", false, kIconGlobe);
            c.menuItem("Attach File...", false, kIconAttach);
            c.menuItem("Send to Shared Folder", false, kIconShare);
            c.menuItem("Open Dump in Debugger", false, kIconBug);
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
    const bool desync = r.entry.kind == Kind::Desync;
    const bool canPlay = playable(r) != nullptr;
    const char* about = canPlay ? desync ? tr("Opens the recording of that match in the editor, at the first tick that differs") : tr("Plays the recording in the editor and pauses where the report was made")
                                : desync ? tr("There is no recording of that match in the list") : tr("This report has no input recording (made outside a match)");
    ImGui::BeginDisabled(!canPlay);
    if (mkkit::actionButton(kIconLaunch, tr("Open in Editor"), {.primary = true, .iconFont = iconFont})) openInEditor(r);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", about);
    if (!desync) {
        ImGui::SameLine();
        ImGui::BeginDisabled(!r.recording.valid);
        if (mkkit::actionButton(kIconSave, tr("Save as Scenario"), {.iconFont = iconFont})) saveAsScenario(r);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", tr("Turns the recording into a scenario test in the project's tests/ folder, with every state value at the report's tick as checks. Keep the checks that show the bug."));
    }
    ImGui::SameLine();
    if (iconButton(kIconCopy, tr("Copy Info"), tr("The report as text, for an issue tracker"))) copyInfo(r);
    ImGui::SameLine();
    if (iconButton(kIconFolderOpen, tr("Show File"), tr("Opens the folder that holds the file"))) SDL_OpenURL(("file:///" + folderOf(r.entry.path)).c_str());
    ImGui::SameLine();
    if (iconButton(kIconGlobe, tr("Report as Issue..."), tr("Fills in a new issue on GitHub with what the report says"))) startIssue(r);
    if (r.entry.from.empty() && !m_settings.sharedReports.empty()) {
        ImGui::SameLine();
        if (iconButton(kIconShare, tr("Send to Shared Folder"), m_settings.sharedReports.c_str())) share(r);
    }
    if (r.hasDump) {
        ImGui::SameLine();
        if (iconButton(kIconBug, tr("Open Dump in Debugger"), tr("Opens crash.dmp with the program that opens .dmp files (Visual Studio, WinDbg), the symbols of its build beside it"))) openDump(r);
    }
    ImGui::SameLine();
    if (iconButton(kIconDelete, tr("Delete"), tr("Moves it to the trash. Asks first"))) m_confirmDelete = true;

    if (!r.error.empty()) {
        ImGui::TextColored(mkkit::danger(), "%s", trf("Cannot read: %s", said(r.error).c_str()).c_str());
        return;
    }
    drawOpenAtTick(r);
    if (desync) {
        ImGui::Spacing();
        ImGui::TextWrapped("%s", r.desyncSite.c_str());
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
    if (r.entry.kind != Kind::Replay) drawTriage(r);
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
        } else if (r.entry.kind != Kind::Replay && !desync) {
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
    if (desync && ImGui::BeginTabItem(tr("What differs"))) {
        drawDesync(r);
        ImGui::EndTabItem();
    }
    if (!r.stack.frames.empty() && ImGui::BeginTabItem(tr("Call stack"))) {
        if (!r.stackProblem.empty()) ImGui::TextWrapped("%s", trf("No function names: %s", r.stackProblem.c_str()).c_str());
        outputBox("##stack", stackText(r.stack));
        ImGui::EndTabItem();
    }
    if (!r.crash.empty() && ImGui::BeginTabItem(tr("Crash"))) {
        outputBox("##crash", r.crash);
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

size_t App::triageTarget() const {
    const size_t selected = static_cast<size_t>(m_selected);
    return std::min(selected, m_decided[selected].from); // the newest that says something counts
}

void App::change(const std::function<void(Triage&)>& change) {
    const size_t target = triageTarget();
    const Triage shown = m_triage[m_decided[static_cast<size_t>(m_selected)].from];
    const Entry entry = m_reports[target].entry;
    std::string error;
    const bool fresh = target != m_decided[static_cast<size_t>(m_selected)].from; // takes over what an older report of this crash says
    if (!changeTriage(entry, userName(), [&](Triage& t) {
            if (fresh) t = shown;
            change(t);
        }, error)) {
        setStatus(trf("Cannot save: %s", said(error).c_str()), true);
        return;
    }
    m_triage[target] = readTriage(entry);
    m_dropScan = m_scan.valid();
    m_rescan = m_rescan || m_dropScan;
    decide();
}

void App::drawTriage(const Report& r) {
    const GroupTriage decided = m_decided[static_cast<size_t>(m_selected)];
    const Triage& now = m_triage[decided.from];
    if (m_edit.path != r.entry.path || (m_edit.changed != now.changed && !ImGui::IsAnyItemActive())) m_edit = {r.entry.path, now.changed, now, {}, -1.0};
    Triage& t = m_edit.fields;
    std::string summary = statusLabel(now.status);
    if (!now.owner.empty()) summary += ", " + now.owner;
    if (!now.note.empty()) summary += ", " + now.note.substr(0, now.note.find('\n'));
    if (!form::foldSection(tr("What we know"), summary.c_str(), true)) return;
    ImGui::PushID("triage");
    if (decided.cameBack) ImGui::TextColored(mkkit::danger(), "%s", tr("It was fixed, but came again in a version that should have the fix"));

    form::label(tr("Status"));
    if (ImGui::BeginCombo("##status", statusLabel(t.status))) {
        for (const Status s : {Status::New, Status::Open, Status::Fixed, Status::Closed})
            if (ImGui::Selectable(statusLabel(s), s == t.status)) change([s](Triage& d) { d.status = s; });
        ImGui::EndCombo();
    }
    if (t.status == Status::Fixed) {
        form::label(tr("Fixed in"), tr("The game version that has the fix. A report from it or a later one shows that the crash came back"));
        if (inputText("##fixedin", t.fixedIn, tr("version")).changed) change([&](Triage& d) { d.fixedIn = t.fixedIn; });
    }
    const float width = form::label(tr("Owner"), tr("Who looks into it"));
    const float me = ImGui::CalcTextSize(tr("Me")).x + ImGui::GetStyle().FramePadding.x * 2.0f;
    ImGui::SetNextItemWidth(width - me - ImGui::GetStyle().ItemSpacing.x);
    if (inputText("##owner", t.owner).changed) change([&](Triage& d) { d.owner = t.owner; });
    ImGui::SameLine();
    if (ImGui::Button(tr("Me"))) change([](Triage& d) { d.owner = userName(); });

    const std::string address = issueUrl(m_settings.github, now.issue);
    const float row = form::label(tr("Issue"), tr("Its number on GitHub, or any address"));
    if (!address.empty()) ImGui::SetNextItemWidth(row - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x);
    if (inputText("##issue", t.issue, "#12").changed) change([&](Triage& d) { d.issue = t.issue; });
    if (!address.empty()) {
        ImGui::SameLine();
        if (mkkit::iconButton(kIconLaunch, tr("Open Issue"), {.iconFont = iconFont, .detail = address.c_str()})) SDL_OpenURL(address.c_str());
    }
    form::label(tr("Note"), nullptr, form::kWide);
    if (inputLines("##note", t.note, ImVec2(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 4.0f)).changed) change([&](Triage& d) { d.note = t.note; });

    form::label(tr("Files"), tr("A picture, a video or a save that belongs to the report"));
    if (iconButton(kIconAttach, tr("Attach File..."), tr("Copies a file beside the report"))) {
        m_attachTo = r.entry.path;
        m_attach.openFiles(window, {});
    }
    if (m_edit.filesRead < 0.0 || ImGui::GetTime() - m_edit.filesRead > 1.0) m_edit.files = attachedFiles(r.entry), m_edit.filesRead = ImGui::GetTime();
    for (const std::string& file : m_edit.files) {
        const std::string name = mkcontract::utf8Of(mkcontract::pathOf(file).filename());
        ImGui::PushID(file.c_str());
        form::label("");
        if (ImGui::Selectable(name.c_str(), false, 0, ImVec2(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() * 1.5f, 0))) SDL_OpenURL(("file:///" + file).c_str());
        ImGui::SameLine();
        if (mkkit::iconButton(kIconDelete, tr("Delete File"), {.iconFont = iconFont, .detail = tr("Moves it to the trash")})) {
            std::string error;
            if (!moveToTrash(file, error)) setStatus(trf("Cannot delete %s: %s", name.c_str(), said(error).c_str()), true);
        }
        ImGui::PopID();
    }
    if (now.touched()) form::labelText(tr("Last change"), now.changed.c_str());
    ImGui::PopID();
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
    ImGui::TextUnformatted(trf("Move %s to the trash?", entry.name.c_str()).c_str());
    if (!entry.from.empty()) ImGui::TextUnformatted(tr("It is in the shared folder: it goes away for everybody."));
    if (mkkit::actionButton(kIconDelete, tr("Delete"), {.primary = true, .iconFont = iconFont})) {
        std::string error;
        if (trashReport(entry, error)) setStatus(trf("Moved %s to the trash", entry.name.c_str()), false);
        else setStatus(trf("Cannot delete %s: %s", entry.name.c_str(), said(error).c_str()), true);
        if (!entry.from.empty()) m_sinceShared = 1e9;
        refresh();
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (mkkit::actionButton(kIconCancel, tr("Cancel"), {.iconFont = iconFont}) || mkkit::cancelPressed()) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void App::startIssue(const Report& r) {
    if (m_issue.made.valid()) return;
    m_issue.open = true;
    m_issue.entry = r.entry;
    m_issue.title = issueTitle(r);
    m_issue.body = issueBody(r);
    m_issue.error.clear();
}

void App::drawIssuePopup() {
    const bool working = m_issue.made.valid();
    if (isReady(m_issue.made)) {
        const auto [ok, reply] = m_issue.made.get();
        if (ok) {
            std::string error;
            const std::string address = reply;
            if (!changeTriage(m_issue.entry, userName(), [&](Triage& t) {
                    t.issue = address;
                    if (t.status == Status::New) t.status = Status::Open;
                }, error))
                setStatus(trf("Cannot save: %s", said(error).c_str()), true);
            setStatus(trf("Made the issue %s", address.c_str()), false);
            m_issue.open = false;
            m_dropScan = m_scan.valid();
            if (!m_issue.entry.from.empty()) m_sinceShared = 1e9;
            refresh();
        } else {
            m_issue.error = reply;
        }
    }
    const char* id = "###issue";
    if (m_issue.open && !ImGui::IsPopupOpen(id)) ImGui::OpenPopup(id);
    ImGui::SetNextWindowSize(ImVec2(620.0f * form::dpi(), 520.0f * form::dpi()), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal((std::string(tr("New Issue")) + id).c_str(), nullptr, ImGuiWindowFlags_NoSavedSettings)) return;
    if (!m_issue.open) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    const std::string& repository = m_settings.github;
    form::labelText(tr("Repository"), repository.empty() ? tr("None. Write \"github <owner>/<repo>\" into qa/settings.txt of the project") : repository.c_str());
    form::label(tr("Title"), nullptr, form::kWide);
    inputText("##title", m_issue.title);
    const float below = ImGui::GetFrameHeightWithSpacing() * 2.0f + ImGui::GetTextLineHeightWithSpacing() * (m_issue.error.empty() ? 0.0f : 3.0f);
    inputLines("##body", m_issue.body, ImVec2(-1.0f, std::max(ImGui::GetContentRegionAvail().y - below, ImGui::GetFontSize() * 4.0f)));
    if (!m_issue.error.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, mkkit::danger());
        ImGui::TextWrapped("%s", trf("GitHub's command line said: %s", m_issue.error.c_str()).c_str());
        ImGui::PopStyleColor();
    } else {
        ImGui::TextDisabled("%s", tr("Read it before you send it: a public repository shows it to everybody."));
    }
    ImGui::BeginDisabled(repository.empty() || working || m_issue.title.empty());
    if (mkkit::actionButton(kIconGlobe, tr("Open in Browser"), {.primary = true, .iconFont = iconFont, .tooltip = tr("Opens GitHub's form with this in it. Then write the issue's number into the report")})) {
        SDL_OpenURL(newIssueUrl(repository, m_issue.title, m_issue.body).c_str());
        m_issue.open = false;
    }
    static const bool hasGh = onPath("gh");
    if (hasGh) {
        ImGui::SameLine();
        if (mkkit::actionButton(kIconAdd, tr("Make Issue"), {.iconFont = iconFont, .tooltip = tr("Makes it at once with GitHub's command line (gh), as the account signed in there, and links it to the report")})) {
            m_issue.error.clear();
            m_issue.made = std::async(std::launch::async, [repository, title = m_issue.title, body = m_issue.body] {
                mkkit::RunOptions options;
                options.stop = mkkit::StopMode::Kill;
                options.timeoutSeconds = 60;
                const mkkit::RunResult r = mkkit::runProgram({"gh", "issue", "create", "--repo", repository, "--title", title, "--body", body}, options);
                const size_t at = r.output.rfind("https://"); // the last thing it prints
                if (r.exitCode == 0 && at != std::string::npos) return std::pair(true, r.output.substr(at, r.output.find_first_of(" \r\n", at) - at));
                return std::pair(false, r.output);
            });
        }
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(working);
    if (mkkit::actionButton(kIconCancel, tr("Cancel"), {.iconFont = iconFont}) || (!working && mkkit::cancelPressed())) m_issue.open = false;
    ImGui::EndDisabled();
    if (working) {
        ImGui::SameLine();
        mkkit::spinner();
    }
    ImGui::EndPopup();
}

void App::share(const Report& r) {
    std::string error;
    if (!shareReport(r.entry, m_settings.sharedReports, userAtPc(), error)) {
        setStatus(trf("Cannot send %s: %s", r.entry.name.c_str(), said(error).c_str()), true);
        return;
    }
    setStatus(trf("Sent %s to the shared folder", r.entry.name.c_str()), false);
    m_selectName = r.entry.name; // its row is now the shared one
    m_sinceShared = 1e9;
    refresh();
}

void App::openDump(const Report& r) {
    std::string path, error;
    if (!dumpForDebugger(r, symbolSource(buildRoot(m_project), m_settings.symbols), path, error)) setStatus(trf("Cannot open the dump: %s", said(error).c_str()), true);
    else if (!SDL_OpenURL(("file:///" + path).c_str())) setStatus(trf("No program opens %s", path.c_str()), true);
}

const Report* App::playable(const Report& report) const {
    if (report.entry.kind != Kind::Desync) return report.recording.valid ? &report : nullptr;
    const size_t at = recordingOf(m_reports, report);
    return at == std::string::npos || !m_opensAtTick ? nullptr : &m_reports[at];
}

void App::drawOpenAtTick(const Report& r) {
    const Report* recorded = playable(r);
    if (!recorded || !m_opensAtTick) return;
    const int last = static_cast<int>(recorded->recording.ticks);
    if (m_openTickOf != r.entry.path) {
        m_openTickOf = r.entry.path;
        const long at = std::strtol(r.value("tick").c_str(), nullptr, 10);
        m_openTick = at > 0 ? static_cast<int>(std::min<long>(at, last)) : last;
    }
    const float width = form::label(tr("Tick"), trf("Of the recording's %d. The editor goes there as fast as it can and pauses", last).c_str());
    const float button = mkkit::actionButtonWidth(kIconLaunch, tr("Open at Tick"), {.iconFont = iconFont});
    ImGui::SetNextItemWidth(std::max(width - button - ImGui::GetStyle().ItemSpacing.x, ImGui::GetFontSize() * 6.0f));
    if (ImGui::InputInt("##opentick", &m_openTick, 1, m_project.tickRate ? static_cast<int>(m_project.tickRate) : 30)) m_openTick = std::clamp(m_openTick, 1, std::max(1, last));
    ImGui::SameLine();
    if (mkkit::actionButton(kIconLaunch, tr("Open at Tick"), {.iconFont = iconFont})) openInEditor(r, static_cast<uint32_t>(std::max(1, m_openTick)));
}

void App::drawDesync(const Report& r) {
    const DesyncDiff& d = r.desync;
    if (d.players.size() < 2) {
        ImGui::TextWrapped("%s", trf("Only the dump of player %u is here. The other players' files are on their PCs, in the game's desync folder: send them to the shared folder, or copy them beside this one.",
                                     r.dumps.empty() ? 0u : r.dumps[0].player).c_str());
        return;
    }
    if (d.tick < 0) ImGui::TextWrapped("%s", trf("The hashes of the %u ticks all dumps have are the same: the players parted before or after them.", static_cast<unsigned>(d.commonTicks)).c_str());
    for (const std::string& n : d.notes) ImGui::TextColored(mkkit::warning(), "%s", said(n).c_str());
    if (!d.odd.empty()) {
        std::string who;
        for (const uint32_t p : d.odd) who += (who.empty() ? "" : ", ") + std::to_string(p);
        ImGui::TextWrapped("%s", trf("Not like the others: player %s", who.c_str()).c_str());
    }
    std::vector<const DesyncValue*> rows;
    for (const std::vector<DesyncValue>* list : {&d.state, &d.physics})
        for (const DesyncValue& v : *list)
            if (contains(v.path, m_desyncFilter)) rows.push_back(&v);
    mkkit::searchField("##desyncfilter", tr("Search field"), m_desyncFilter, sizeof(m_desyncFilter), {.shown = static_cast<int>(rows.size()), .total = static_cast<int>(d.state.size() + d.physics.size())});
    if (rows.empty()) {
        if (m_desyncFilter[0]) mkkit::noMatches();
        else mkkit::emptyState(tr("No value in the dumps differs. The state at the tick before may say more: open the recording there."));
        return;
    }
    const int columns = static_cast<int>(d.players.size()) + 1;
    if (!ImGui::BeginTable("##differs", columns, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_Resizable)) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(tr("Field"), 0, 2.0f);
    for (const uint32_t p : d.players) ImGui::TableSetupColumn(trf("Player %u", p).c_str(), 0, 1.5f);
    ImGui::TableHeadersRow();
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(rows.size()));
    while (clipper.Step())
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            const DesyncValue& v = *rows[static_cast<size_t>(i)];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(v.path.c_str());
            ImGui::SetItemTooltip("%s", v.path.c_str());
            for (size_t p = 0; p < v.values.size(); ++p) {
                ImGui::TableNextColumn();
                const bool odd = std::find(d.odd.begin(), d.odd.end(), d.players[p]) != d.odd.end();
                if (v.values[p].empty()) ImGui::TextDisabled("%s", tr("not there"));
                else if (odd) ImGui::TextColored(mkkit::danger(), "%s", v.values[p].c_str());
                else ImGui::TextUnformatted(v.values[p].c_str());
                if (!v.values[p].empty()) ImGui::SetItemTooltip("%s", v.values[p].c_str());
            }
        }
    ImGui::EndTable();
}

void App::openInEditor(const Report& picked, uint32_t tick) {
    const Report* recorded = playable(picked);
    if (!recorded) return;
    const Report& report = *recorded;
    if (!tick && picked.entry.kind == Kind::Desync) tick = static_cast<uint32_t>(std::strtoul(picked.value("tick").c_str(), nullptr, 10));
    std::string file, error;
    if (!editorFile(report, file, error)) {
        setStatus(trf("Cannot open %s: %s", report.entry.name.c_str(), said(error).c_str()), true);
        return;
    }
    startEditor(file, tick, report.entry.name);
}

void App::startEditor(const std::string& file, uint32_t tick, const std::string& name) {
    const std::string editor = editorExe(m_project.engine);
    if (editor.empty()) {
        setStatus(trf("The editor isn't built in %s (build it in MkManager)", m_project.engine.c_str()), true);
        return;
    }
    const std::vector<std::string> args = editorReplayArgs(editor, m_project, file, tick);
    std::vector<const char*> argv;
    for (const std::string& a : args) argv.push_back(a.c_str());
    argv.push_back(nullptr);
    SDL_Process* process = SDL_CreateProcess(argv.data(), false);
    if (!process) {
        setStatus(trf("Cannot start the editor: %s", SDL_GetError()), true);
        return;
    }
    SDL_DestroyProcess(process); // keeps running
    setStatus(trf("Opened %s in the editor", name.c_str()), false);
}

} // namespace mkqa::tool
