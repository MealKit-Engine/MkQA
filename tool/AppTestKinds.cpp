#include "App.h"
#include "AppParts.h"

#include <mkkit/Controls.h>
#include <mkkit/Status.h>
#include <mkkit/Style.h>

#include <mkcontract/Text.h>

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <system_error>
#include <utility>

// The tests that aren't scenarios: performance (numbers, budgets, charts over the builds) and pictures (what was drawn against what was approved)
namespace mkqa::tool {
namespace {

// The names in kPerfMetrics, for the translations
[[maybe_unused]] constexpr const char* kMetricNames[] = {trn("Frame time"), trn("1% worst frames"), trn("Worst frame"), trn("Tick time"), trn("GPU time"), trn("Memory"), trn("GPU memory"), trn("Load time"), trn("Allocations per frame")};

// One value over the builds, from 0 up, a point per build. The sign says the same as the color, and the numbers are under "Builds" too
void drawChart(const PerfSeries& series, const PerfMetric& m, const PerfTest& test, float width) {
    const double* budget = perfValue(test.budgets, m.key);
    double most = budget ? *budget : 0.0, last = 0.0;
    for (const PerfSeries::Point& p : series.points)
        if (const double* v = perfValue(p.perf->values, m.key)) most = std::max(most, *v), last = *v;
    most = most > 0.0 ? most * 1.1 : 1.0;
    ImGui::BeginGroup();
    ImGui::TextUnformatted(tr(m.name));
    ImGui::SameLine();
    ImGui::TextColored(mkkit::textStrong(), "%s", perfText(m, last).c_str());
    if (budget) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", trf("budget %s", perfText(m, *budget).c_str()).c_str());
    }
    const float dpi = form::dpi(), height = 96.0f * dpi, edge = 6.0f * dpi;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::PushID(m.key);
    ImGui::InvisibleButton("##chart", ImVec2(std::max(width, 1.0f), height));
    ImGui::PopID();
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    const size_t count = series.points.size();
    const float step = count > 1 ? (width - 2.0f * edge) / static_cast<float>(count - 1) : 0.0f;
    const auto place = [&](size_t i, double v) {
        return ImVec2(at.x + (count > 1 ? edge + step * static_cast<float>(i) : width * 0.5f), at.y + edge + (height - edge) * static_cast<float>(1.0 - v / most));
    };
    const ImU32 dim = ImGui::GetColorU32(ImGuiCol_TextDisabled), line = ImGui::GetColorU32(mkkit::focus());
    draw.AddLine(ImVec2(at.x, at.y + height), ImVec2(at.x + width, at.y + height), ImGui::GetColorU32(ImGuiCol_Border));
    if (budget) {
        const float y = place(0, *budget).y;
        for (float x = 0.0f; x < width; x += 9.0f * dpi) draw.AddLine(ImVec2(at.x + x, y), ImVec2(at.x + std::min(x + 5.0f * dpi, width), y), dim);
    }
    size_t near = count;
    float nearest = 1e9f;
    ImVec2 before;
    bool started = false;
    for (size_t i = 0; i < count; ++i) {
        const double* v = perfValue(series.points[i].perf->values, m.key);
        if (!v) continue;
        const ImVec2 p = place(i, *v);
        if (started) draw.AddLine(before, p, line, 2.0f * dpi);
        before = p, started = true;
        if (const float away = std::fabs(ImGui::GetMousePos().x - p.x); hovered && away < nearest) nearest = away, near = i;
    }
    if (near < count) draw.AddLine(ImVec2(place(near, 0).x, at.y), ImVec2(place(near, 0).x, at.y + height), ImGui::GetColorU32(ImGuiCol_Border));
    for (size_t i = 0; i < count; ++i) {
        const double* v = perfValue(series.points[i].perf->values, m.key);
        if (!v) continue;
        const ImVec2 p = place(i, *v);
        const float r = (i == near ? 5.0f : 4.0f) * dpi;
        if (series.failed(i, m, test)) {
            const ImU32 bad = ImGui::GetColorU32(mkkit::danger());
            draw.AddLine(ImVec2(p.x - r, p.y - r), ImVec2(p.x + r, p.y + r), bad, 2.5f * dpi);
            draw.AddLine(ImVec2(p.x - r, p.y + r), ImVec2(p.x + r, p.y - r), bad, 2.5f * dpi);
        } else {
            draw.AddCircleFilled(p, r + 1.5f * dpi, ImGui::GetColorU32(ImGuiCol_WindowBg));
            draw.AddCircleFilled(p, r, line);
        }
    }
    if (near < count) {
        const PerfSeries::Point& p = series.points[near];
        std::string about = p.build->label() + "\n" + perfText(m, *perfValue(p.perf->values, m.key)) + "\n" + p.perf->date;
        if (series.failed(near, m, test)) about += std::string("\n") + tr("failed");
        else if (p.perf->accepted) about += std::string("\n") + tr("accepted as usual");
        ImGui::SetTooltip("%s", about.c_str());
    }
    ImGui::EndGroup();
}

// Which parts of the game the hitches of a test's runs went into
void drawBlamed(const PerfRecord& record) {
    const double* count = perfValue(record.values, "hitches");
    if (record.blamed.empty()) {
        if (count && *count > 0.0) {
            ImGui::Spacing();
            ImGui::TextWrapped("%s", tr("The game doesn't say which part took the time: build it with a newer engine."));
        }
        return;
    }
    form::section(tr("What took the time in the hitches of all runs"));
    if (ImGui::BeginTable("##blamed", 5, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn(tr("Part of the game"), 0, 2.4f);
        ImGui::TableSetupColumn(tr("Hitches"), 0, 0.9f);
        ImGui::TableSetupColumn(tr("In the worst"), 0, 1.2f);
        ImGui::TableSetupColumn(tr("A normal frame"), 0, 1.2f);
        ImGui::TableSetupColumn(tr("That frame"), 0, 1.6f);
        ImGui::TableHeadersRow();
        for (const HitchSystem& s : record.blamed) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextWrapped("%s", s.name.empty() ? tr("Not in a timed part") : s.name.c_str());
            ImGui::TableNextColumn();
            ImGui::Text("%u", s.count);
            ImGui::TableNextColumn();
            ImGui::TextColored(mkkit::danger(), "%.1f ms", static_cast<double>(s.ms));
            ImGui::TableNextColumn();
            ImGui::Text("%.1f ms", static_cast<double>(s.usual));
            ImGui::TableNextColumn();
            ImGui::TextWrapped("%s", trf("%.0f ms at %.1f s", static_cast<double>(s.frame), static_cast<double>(s.at)).c_str());
        }
        ImGui::EndTable();
    }
}

long long changedAt(const std::string& file) {
    std::error_code ec;
    const auto t = std::filesystem::last_write_time(mkcontract::pathOf(file), ec);
    return ec ? 0 : static_cast<long long>(t.time_since_epoch().count());
}

} // namespace

void App::acceptNumbers(const TestItem& item) {
    std::string error;
    if (!acceptPerf(resultsFolder(m_project, m_settings), item.id, error)) {
        setStatus(trf("Cannot save: %s", said(error).c_str()), true);
        return;
    }
    if (const auto it = m_results.find(item.id); it != m_results.end()) {
        std::erase_if(it->second.failures, [](const std::string& f) { return f.find(", usually ") != std::string::npos; });
        if (it->second.failures.empty() && it->second.failedRuns == 0) it->second.state = TestState::Passed;
    }
    refreshHistory();
    setStatus(trf("The numbers of %s are the usual ones now", item.id.c_str()), false);
}

// Every frame of the last run on this PC, from the file the game wrote: a hitch stands out, where an average hides it
void App::drawFrames(const std::string& run) {
    const std::string path = mkcontract::joinPath(mkcontract::joinPath(workFolder(m_project), "performance"), run + ".txt.frames");
    std::error_code ec;
    const auto time = std::filesystem::last_write_time(mkcontract::pathOf(path), ec);
    if (ec) return;
    const std::string key = path + "|" + std::to_string(static_cast<long long>(time.time_since_epoch().count())) /* 128 bits with libc++ */;
    if (key != m_framesKey) {
        std::string text;
        mkcontract::readFile(path, text);
        m_framesKey = key, m_frames = parseFrames(text), m_hitches = hitches(m_frames);
        std::string zones; // beside it, from engine module game 0.2.115 on
        mkcontract::readFile(path.substr(0, path.size() - 6) + "zones", zones);
        m_blames = blameHitches(m_frames, parseZones(zones));
    }
    if (m_frames.empty()) return;
    form::section(tr("Every frame of the last run"));
    float worst = 0.0f;
    double seconds = 0.0, worstSecond = 0.0;
    for (size_t i = 0; i < m_frames.size(); ++i) {
        if (m_frames[i] > worst) worst = m_frames[i], worstSecond = seconds / 1000.0;
        seconds += m_frames[i];
    }
    ImGui::TextDisabled("%s", trf("%u frames, %u hitch(es), the longest %.1f ms at %.1f s", static_cast<unsigned>(m_frames.size()), static_cast<unsigned>(m_hitches.size()), static_cast<double>(worst), worstSecond).c_str());
    // At most one bar a pixel, each the longest frame it stands for, so no hitch gets lost
    const float width = ImGui::GetContentRegionAvail().x;
    const size_t bars = std::min(m_frames.size(), static_cast<size_t>(std::max(1.0f, width)));
    std::vector<float> shown(bars, 0.0f);
    for (size_t i = 0; i < m_frames.size(); ++i) shown[i * bars / m_frames.size()] = std::max(shown[i * bars / m_frames.size()], m_frames[i]);
    ImGui::PlotHistogram("##frames", shown.data(), static_cast<int>(bars), 0, nullptr, 0.0f, std::max(worst, 1.0f), ImVec2(width, 90.0f * form::dpi()));
    if (ImGui::IsItemHovered()) {
        const float at = (ImGui::GetMousePos().x - ImGui::GetItemRectMin().x) / std::max(1.0f, width);
        const size_t bar = std::min(bars - 1, static_cast<size_t>(std::max(0.0f, at) * static_cast<float>(bars)));
        // The longest hitch among the frames the bar stands for says what it was
        const HitchBlame* blame = nullptr;
        for (const HitchBlame& b : m_blames)
            if (b.frame * bars / m_frames.size() == bar && (!blame || m_frames[b.frame] > m_frames[blame->frame])) blame = &b;
        if (blame)
            ImGui::SetTooltip("%.1f ms\n%s: %.1f ms\n%s: %.1f ms", static_cast<double>(shown[bar]), blame->name.empty() ? tr("Not in a timed part") : blame->name.c_str(), static_cast<double>(blame->ms),
                              tr("A normal frame"), static_cast<double>(blame->usual));
        else ImGui::SetTooltip("%.1f ms", static_cast<double>(shown[bar]));
    }
}

void App::drawPerformance(const TestItem& item) {
    const auto test = std::find_if(m_perfTests.begin(), m_perfTests.end(), [&](const PerfTest& t) { return t.name == item.name; });
    if (test == m_perfTests.end()) return;
    const std::vector<PerfSeries> all = perfSeries(m_builds, item.id);
    // Of the PC that measured last
    const PerfSeries* series = nullptr;
    for (const PerfSeries& s : all)
        if (!series || s.points.back().perf->date > series->points.back().perf->date) series = &s;
    ImGui::BeginChild("##performance");
    ImGui::PushID(item.id.c_str());
    if (series) ImGui::TextDisabled("%s", trf("Measured on %s", series->pc.c_str()).c_str());
    else ImGui::TextWrapped("%s", tr("Not measured yet. [Run] plays the same bot match every time and keeps the numbers with the build."));

    const PerfRecord* last = series ? series->points.back().perf : nullptr;
    const PerfValues usual = last ? middleValues(perfBefore(m_builds, series->points.back().build->id, item.id, last->pc, last->settings)) : PerfValues();
    if (ImGui::BeginTable("##numbers", 4, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn(tr("Value"), 0, 2.0f);
        ImGui::TableSetupColumn(tr("Last run"), 0, 1.3f);
        ImGui::TableSetupColumn(tr("Usual"), 0, 1.3f);
        ImGui::TableSetupColumn(tr("Budget"), 0, 1.3f);
        ImGui::TableHeadersRow();
        static std::string typing;
        static ImGuiID typed = 0;
        for (const PerfMetric& m : kPerfMetrics) {
            const double* now = last ? perfValue(last->values, m.key) : nullptr;
            const double* old = perfValue(usual, m.key);
            const double* budget = perfValue(test->budgets, m.key);
            ImGui::PushID(m.key);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(tr(m.name));
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            const bool over = now && !perfProblems({.name = {}, .scene = {}, .slower = test->slower, .budgets = budget ? PerfValues{{m.key, *budget}} : PerfValues{}}, {{m.key, *now}}, old ? std::vector<PerfValues>{{{m.key, *old}}} : std::vector<PerfValues>{}).empty();
            if (over) ImGui::TextColored(mkkit::danger(), "%s !", perfText(m, *now).c_str());
            else if (now) ImGui::TextUnformatted(perfText(m, *now).c_str());
            else ImGui::TextDisabled("-");
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            if (old) ImGui::TextUnformatted(perfText(m, *old).c_str());
            else ImGui::TextDisabled("-");
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            const ImGuiID here = ImGui::GetID("##budget");
            char number[32] = "";
            if (budget) std::snprintf(number, sizeof(number), "%.6g", *budget);
            std::string text = typed == here ? typing : number;
            const TextEdit e = inputText("##budget", text, m.unit[0] ? m.unit : tr("none"));
            if (e.typing) typed = here, typing = text;
            else if (typed == here) typed = 0;
            text = mkcontract::trim(text);
            if (e.changed && text != number) {
                char* end = nullptr;
                const double limit = std::strtod(text.c_str(), &end);
                std::string file;
                if (!text.empty() && (*end || limit <= 0.0)) setStatus(trf("Not saved: %s", tr("a budget is a number above 0")), true);
                else if (!mkcontract::readFile(perfFile(m_project), file) || !mkcontract::writeFile(perfFile(m_project), withBudget(file, item.name, m.key, text))) setStatus(trf("Cannot write %s", perfFile(m_project).c_str()), true);
                m_itemsKey.clear(); // read again
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (last) drawBlamed(*last);
    drawFrames(item.name);
    ImGui::TextDisabled("%s", test->slower > 0.0 ? trf("Fails over a budget, or when %d%% more than usual on the same PC", static_cast<int>(std::lround(test->slower))).c_str() : tr("Fails over a budget"));

    if (series) {
        form::section(tr("Over the builds"));
        const float gap = 20.0f * form::dpi(), room = ImGui::GetContentRegionAvail().x;
        const int columns = std::max(1, static_cast<int>((room + gap) / (260.0f * form::dpi() + gap)));
        const float width = std::floor((room - gap * static_cast<float>(columns - 1)) / static_cast<float>(columns));
        int n = 0;
        for (const PerfMetric& m : kPerfMetrics) {
            if (!series->has(m)) continue;
            if (n++ % columns) ImGui::SameLine(0.0f, gap);
            else if (n > 1) ImGui::Spacing();
            drawChart(*series, m, *test, width);
        }
    }
    ImGui::PopID();
    ImGui::EndChild();
}

std::vector<TestItem> App::unapproved() const {
    std::vector<TestItem> out;
    for (const TestItem& i : m_items) {
        const auto it = m_results.find(i.id);
        if (i.kind == TestKind::Picture && i.backend.empty() && it != m_results.end() && it->second.state == TestState::Failed && mkcontract::pathExists(shotPicture(m_project, i.id))) out.push_back(i);
    }
    return out;
}

void App::approvePictures(const std::vector<TestItem>& items) {
    std::vector<TestItem> again;
    for (const TestItem& i : items) {
        std::string error;
        if (approvePicture(m_project, i.id, i.name, error)) again.push_back(i);
        else setStatus(trf("Cannot approve %s: %s", i.name.c_str(), said(error).c_str()), true);
    }
    if (again.empty()) return;
    setStatus(again.size() == 1 ? trf("Approved %s", pathFrom(m_project.directory, approvedPicture(m_project, again[0].name)).c_str()) : trf("Approved %d pictures", static_cast<int>(again.size())), false);
    m_view.looked = -1.0;
    run(again); // drawn once more, it has to come out the same
}

void App::dropPictures() {
    for (PictureView::Layer* l : {&m_view.approved, &m_view.drawn, &m_view.difference})
        if (l->texture) SDL_DestroyTexture(l->texture);
    const int mode = m_view.mode;
    m_view = {};
    m_view.mode = mode;
}

void App::drawPicture(const TestItem& item) {
    const std::string files[] = {approvedPicture(m_project, item.name), shotPicture(m_project, item.id), diffPicture(m_project, item.id)};
    if (m_view.id != item.id || ImGui::GetTime() - m_view.looked > 1.0 || m_view.looked < 0.0) {
        long long stamp = 1;
        for (const std::string& f : files) stamp = stamp * 31 + changedAt(f) % 1000000007;
        if (m_view.id != item.id || m_view.stamp != stamp) {
            dropPictures();
            m_view.id = item.id, m_view.stamp = stamp;
            PictureView::Layer* layers[] = {&m_view.approved, &m_view.drawn, &m_view.difference};
            for (size_t i = 0; i < std::size(files); ++i) {
                Picture picture;
                std::string error;
                if (!loadPicture(files[i], picture, error)) continue;
                SDL_Surface* surface = SDL_CreateSurfaceFrom(picture.width, picture.height, SDL_PIXELFORMAT_RGBA32, picture.rgba.data(), picture.width * 4);
                if (!surface) continue;
                layers[i]->texture = SDL_CreateTextureFromSurface(renderer, surface);
                layers[i]->width = static_cast<float>(picture.width), layers[i]->height = static_cast<float>(picture.height);
                SDL_DestroySurface(surface);
            }
        }
        m_view.looked = ImGui::GetTime();
    }
    const PictureView::Layer &approved = m_view.approved, &drawn = m_view.drawn, &difference = m_view.difference;
    if (!approved.texture && !drawn.texture) {
        mkkit::emptyState(tr("Not drawn yet. [Run] draws it, then look at it and approve it."));
        return;
    }
    const auto shot = std::find_if(m_shots.begin(), m_shots.end(), [&](const Shot& s) { return s.name == item.name; });
    int mode = m_view.mode;
    if (mode == 2 && !difference.texture) mode = 0;
    const auto pick = [&](const char* name, int which, bool can) {
        bool on = mode == which;
        ImGui::BeginDisabled(!can);
        if (form::chip(name, &on)) m_view.mode = mode = which;
        ImGui::EndDisabled();
        ImGui::SameLine();
    };
    pick(tr("Side by side"), 0, true);
    pick(tr("Slider"), 1, approved.texture && drawn.texture);
    pick(tr("Difference"), 2, difference.texture != nullptr);
    if (shot != m_shots.end()) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", trf("%g%% of the picture may be off by more than %d of 255", shot->tolerance.percent, shot->tolerance.difference).c_str());
        ImGui::SetItemTooltip("%s", tr("\"tolerance\" and \"ignore\" lines in tests/golden/shots.txt change it"));
    } else ImGui::NewLine();

    ImGui::BeginChild("##picture");
    const auto id = [](const PictureView::Layer& l) { return reinterpret_cast<ImTextureID>(l.texture); };
    const auto fitted = [](const PictureView::Layer& l, float width, float height) {
        const float scale = std::min({1.0f, width / std::max(1.0f, l.width), height / std::max(1.0f, l.height)});
        return ImVec2(std::max(1.0f, l.width * scale), std::max(1.0f, l.height * scale));
    };
    const ImVec2 room = ImGui::GetContentRegionAvail();
    const float text = ImGui::GetTextLineHeightWithSpacing();
    if (mode == 0) {
        // Beside each other where the panel is wide, else one above the other
        const float gap = ImGui::GetStyle().ItemSpacing.x;
        const bool beside = room.x > room.y;
        const ImVec2 each = beside ? ImVec2((room.x - gap) * 0.5f, room.y - text) : ImVec2(room.x, room.y * 0.5f - text - ImGui::GetStyle().ItemSpacing.y);
        const auto one = [&](const char* name, const PictureView::Layer& l, const char* none) {
            ImGui::BeginGroup();
            ImGui::TextDisabled("%s", name);
            if (l.texture) ImGui::Image(id(l), fitted(l, each.x, each.y));
            else {
                ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + each.x);
                ImGui::TextUnformatted(none);
                ImGui::PopTextWrapPos();
            }
            ImGui::EndGroup();
        };
        one(tr("Approved"), approved, tr("None yet: look at the other one, then press [Approve Picture]"));
        if (beside) ImGui::SameLine(each.x + gap);
        one(tr("Last run"), drawn, tr("Not drawn on this PC yet"));
    } else if (mode == 1 && approved.texture && drawn.texture) {
        ImGui::TextDisabled("%s", tr("Left of the line the approved picture, right of it the last run"));
        const ImVec2 size = fitted(approved, room.x, room.y - text), at = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##slider", size);
        if (ImGui::IsItemActive()) m_view.split = std::clamp((ImGui::GetMousePos().x - at.x) / size.x, 0.0f, 1.0f);
        if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        ImDrawList& draw = *ImGui::GetWindowDrawList();
        const float x = at.x + size.x * m_view.split;
        const ImVec2 end(at.x + size.x, at.y + size.y);
        draw.AddImage(id(approved), at, ImVec2(x, end.y), ImVec2(0, 0), ImVec2(m_view.split, 1));
        draw.AddImage(id(drawn), ImVec2(x, at.y), end, ImVec2(m_view.split, 0), ImVec2(1, 1));
        draw.AddLine(ImVec2(x, at.y), ImVec2(x, end.y), IM_COL32(255, 255, 255, 230), 2.0f * form::dpi());
    } else if (difference.texture) {
        ImGui::TextDisabled("%s", tr("Red is what differs from the approved picture"));
        ImGui::Image(id(difference), fitted(difference, room.x, room.y - text));
    }
    ImGui::EndChild();
}

void App::drawNewTest() {
    ImGui::BeginDisabled(!m_project.valid);
    if (mkkit::actionButton(kIconAdd, tr("New Test..."), {.iconFont = iconFont, .tooltip = tr("A gameplay, picture or performance test. A scenario can be saved from a report too")})) {
        m_new.error.clear();
        ImGui::OpenPopup("##newtest");
    }
    ImGui::EndDisabled();
    if (!ImGui::BeginPopup("##newtest")) return;
    ImGui::Dummy(ImVec2(420.0f * form::dpi(), 0.0f));
    const char* kinds[] = {tr("Picture of the game"), tr("Picture of a menu"), tr("Picture of a scene"), tr("Performance test"), tr("Gameplay test")};
    constexpr int kGameplay = 4, kOrder[] = {kGameplay, 0, 1, 2, 3}; // the usual kind first
    form::label(tr("Kind"));
    if (ImGui::BeginCombo("##kind", kinds[m_new.kind])) {
        for (const int i : kOrder)
            if (ImGui::Selectable(kinds[i], i == m_new.kind)) m_new.kind = i;
        ImGui::EndCombo();
    }
    form::label(tr("Name"));
    inputText("##name", m_new.name, tr("a name, such as arena"));
    if (m_new.kind == kGameplay) {
        form::label(tr("Length"), tr("Ticks or time the test runs for"));
        inputText("##length", m_new.length, "300, 5s");
        form::label(tr("Seed"));
        if (ImGui::InputInt("##newseed", &m_new.seed)) m_new.seed = std::max(0, m_new.seed);
        form::label(tr("Recording"), tr("An input recording in tests/. Without one the bot plays"));
        inputText("##recording", m_new.recording, tr("none, the bot plays"));
    }
    if (m_new.kind == 0) {
        form::label(tr("Tick or time"), tr("The bot plays until then, the same way every time"));
        inputText("##when", m_new.when, "300, 2.5s");
    } else if (m_new.kind == 1) {
        form::label(tr("Frame"), tr("Counted from the start of the program, 60 a second"));
        if (ImGui::InputInt("##frame", &m_new.frame, 30)) m_new.frame = std::clamp(m_new.frame, 1, 100000);
        form::label(tr("Press"), tr("Buttons to press on the way, by frame and widget name. Empty: the first menu"));
        inputText("##press", m_new.press, "60:settings");
    }
    if (m_new.kind != 1) {
        form::label(tr("Scene"));
        mkkit::assetField("##scene", m_new.scene, m_scenes);
    }
    if (m_new.kind == 2) {
        form::label(tr("Camera"), tr("Its place x y z in meters, then yaw and pitch in degrees"));
        inputText("##camera", m_new.camera, "0 3 -8 0 0");
    }
    if (m_new.kind == kGameplay) ImGui::TextWrapped("%s", tr("Then say under Checks what must be true, such as a field's value after 3s."));
    if (!m_new.error.empty()) ImGui::TextColored(mkkit::danger(), "%s", said(m_new.error).c_str());
    ImGui::BeginDisabled(mkcontract::trim(m_new.name).empty());
    if (mkkit::actionButton(kIconAdd, tr("Add"), {.primary = true, .iconFont = iconFont})) {
        std::string name = mkcontract::trim(m_new.name);
        std::replace(name.begin(), name.end(), ' ', '_'); // the files split lines at spaces
        const std::string scene = mkcontract::trim(m_new.scene);
        const std::string id = (m_new.kind == 3 ? "performance " : "picture ") + name;
        const std::string file = m_new.kind == 3 ? perfFile(m_project) : shotsFile(m_project);
        std::string before, line;
        const bool there = mkcontract::readFile(file, before);
        m_new.error.clear();
        bool ok = true;
        if (m_new.kind == kGameplay) {
            const std::string folder = mkcontract::joinPath(m_project.directory, "tests");
            const std::string path = mkcontract::joinPath(folder, name + ".scenario");
            const std::string length = mkcontract::trim(m_new.length);
            std::error_code ec;
            if (name.find_first_of("<>:\"/\\|?*.") != std::string::npos) m_new.error = tr("The name can't have \\ / : * ? \" < > | or a dot");
            else if (!isTime(length) || tickOf(length, m_project.tickRate) == 0) m_new.error = tr("Length is a number of ticks (300) or a time (5s)");
            else if (mkcontract::pathExists(path)) m_new.error = trf("tests/%s.scenario is there already", name.c_str());
            else {
                ScenarioDoc doc = ScenarioDoc::parse("");
                doc.setValue("seed", std::to_string(m_new.seed));
                doc.setValue("scene", scene);
                doc.setValue("inputs", mkcontract::trim(m_new.recording));
                doc.setValue("ticks", std::to_string(tickOf(length, m_project.tickRate)));
                std::filesystem::create_directories(mkcontract::pathOf(folder), ec);
                if (!mkcontract::writeFile(path, doc.text())) m_new.error = trf("Cannot write %s", path.c_str());
                else {
                    refreshTests();
                    m_testSelected = name, m_testsPage = true;
                    m_new.name.clear();
                    ImGui::CloseCurrentPopup();
                }
            }
            ok = false; // nothing to check below
        } else if (m_new.kind == 3) {
            line = name + (scene.empty() ? "" : " scene " + scene);
            ok = mkcontract::writeFile(file, withPerfRun(before, line));
            if (!ok) m_new.error = trf("Cannot write %s", file.c_str());
        } else {
            line = m_new.kind == 2 ? name + " " + (scene.empty() ? "?" : scene) + " " + mkcontract::trim(m_new.camera)
                 : m_new.kind == 1 ? "game " + name + " frame " + std::to_string(m_new.frame) + (m_new.press.empty() ? "" : " press " + m_new.press)
                                   : "game " + name + " tick " + mkcontract::trim(m_new.when) + (scene.empty() ? "" : " scene " + scene);
            ok = addShot(m_project, line, m_new.error);
        }
        if (ok) { // read as every run will read it; a line nobody can read goes out again
            const size_t problems = m_testProblems.size();
            m_itemsKey.clear();
            refreshTests();
            const bool found = std::any_of(m_items.begin(), m_items.end(), [&](const TestItem& i) { return i.id == id; });
            if (!found || m_testProblems.size() > problems) {
                m_new.error = m_testProblems.empty() ? std::string(tr("that line can't be read")) : m_testProblems.back();
                std::error_code ec;
                if (there) mkcontract::writeFile(file, before);
                else std::filesystem::remove(mkcontract::pathOf(file), ec);
                m_itemsKey.clear();
                refreshTests();
            } else {
                m_testSelected = id, m_testsPage = true;
                m_new.name.clear();
                ImGui::CloseCurrentPopup();
            }
        }
    }
    ImGui::EndDisabled();
    ImGui::EndPopup();
}

} // namespace mkqa::tool
