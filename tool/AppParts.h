#pragma once

// Glyphs and small pieces the parts of the App share (App.cpp, AppReports.cpp, AppTests.cpp)
#include "Strings.h"
#include "mkqa/Reports.h"
#include "mkqa/Scenarios.h"
#include "Reasons.h"

#include <mkcontract/Files.h>
#include <mkkit/Form.h>

#include <imgui.h>

#include <chrono>
#include <filesystem>
#include <future>
#include <string>
#include <vector>

namespace mkqa::tool {
namespace form = mktool::form;

// Glyphs from engine docs/TOOL_DESIGN.md section 2 (Fluent UI System Icons, names in comments)
inline constexpr const char* kIconFolderOpen = "\xEF\x90\xAE"; // folder_open show in Explorer
inline constexpr const char* kIconLaunch = "\xEF\x96\x82";     // open open in its program
inline constexpr const char* kIconCopy = "\xEF\x8C\xAB";       // copy
inline constexpr const char* kIconDelete = "\xEF\x8D\x8C";     // delete delete files
inline constexpr const char* kIconPlay = "\xEF\x98\x85";       // play
inline constexpr const char* kIconCancel = "\xEF\x8D\xA9";     // dismiss
inline constexpr const char* kIconStop = "\xEF\x9C\xAA";       // stop
inline constexpr const char* kIconBug = "\xEE\x88\x86";        // bug: the reports panel, the dump in a debugger
inline constexpr const char* kIconWarning = "\xEF\xA1\xA9";    // warning: a crash
inline constexpr const char* kIconBeaker = "\xEF\x87\x97";     // beaker: the tests panel
inline constexpr const char* kIconSave = "\xEF\x99\xBF";       // save
inline constexpr const char* kIconAccept = "\xEF\x8A\x94";     // checkmark
inline constexpr const char* kIconInspector = "\xEE\xA2\xBD";  // panel_right: the detail panel
inline constexpr const char* kIconAdd = "\xEF\x84\x89";        // add
inline constexpr const char* kIconGlobe = "\xEF\x91\x9A";      // globe: a web page
inline constexpr const char* kIconShare = "\xEF\x9A\xAF";      // share: into the shared folder
inline constexpr const char* kIconAttach = "\xEF\x86\xA9";     // attach a file
inline constexpr const char* kIconSettings = "\xEF\x9A\xA9";   // settings
inline constexpr const char* kIconUndo = "\xEF\x86\x99";       // arrow_undo
inline constexpr const char* kIconRedo = "\xEF\x85\xAE";       // arrow_redo
inline constexpr const char* kIconHistory = "\xEF\x91\xBE";    // history: the history panel
inline constexpr const char* kIconCompare = "\xEE\xAD\xA0";    // split_vertical: a desync, two pictures side by side
inline constexpr const char* kIconChecklist = "\xEE\x8D\xA1";  // clipboard_task_list_ltr: the checklists panel

bool contains(const std::string& text, const char* query); // upper and lower case alike
std::string folderOf(const std::string& path);
std::string baseName(const std::string& path);
const char* kindLabel(Kind kind);
const char* testKindLabel(TestKind kind);

// Text that can be selected and copied, over the rest of the panel or height
void outputBox(const char* id, const std::string& text, float height = -1.0f);

// InputText over a std::string. changed: Enter or the focus went elsewhere after a change
struct TextEdit {
    bool typing = false, changed = false;
};
TextEdit inputText(const char* id, std::string& text, const char* hint = nullptr, ImGuiInputTextFlags flags = 0);
TextEdit inputLines(const char* id, std::string& text, ImVec2 size);

template <typename T>
bool isReady(const std::future<T>& f) { return f.valid() && f.wait_for(std::chrono::seconds(0)) == std::future_status::ready; }

} // namespace mkqa::tool
