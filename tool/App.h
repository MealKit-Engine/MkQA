#pragma once

// MkQA screen: docked panels - the game's reports and its scenario tests on the left (tabs), the chosen one on the right. Window/fonts/loop are in main.cpp.
#include "Loader.h"
#include "mkqa/Reports.h"
#include "mkqa/Tests.h"

#include <mkkit/Jobs.h>
#include <mkkit/ProjectIcons.h>
#include <mkkit/Projects.h>
#include <mkkit/Shell.h>
#include <mkkit/Status.h>

#include <map>
#include <filesystem>
#include <future>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

struct SDL_Renderer;
struct SDL_Texture;
struct SDL_Window;

namespace mkqa::tool {

class App {
public:
    SDL_Window* window = nullptr;
    bool iconFont = false; // the icon font merged into the UI font (mkkit/Fonts.h)
    std::string languageOverride; // --lang: used instead of the suite language, which isn't followed then
    SDL_Renderer* renderer = nullptr;

    // project: --project folder (else the most recent project); select: file name to select (--select); file: a recording or report to show (--file)
    void init(const std::string& project, const std::string& select, const std::string& file, const std::string& userDir);
    void finishLoading(); // waits for the reports being read (--command, --frames)
    mkkit::Shell& shell() { return m_shell; } // command line --command, --palette
    void showCrash(const std::string& report); // of MkQA itself, the last time it ran (mkkit/CrashNotice.h)
    void showTests() { m_selectTests = true; } // --tests
    bool wantsQuit() const { return m_quit; }  // the "Quit" command
    void frame(double dt);
    void shutdown();
    std::string title() const;

private:
    // Commands: shortcuts, palette and the shortcuts window (engine docs/TOOL_DESIGN.md section 4 "Commands")
    void buildCommands(const std::string& userDir);
    void paletteItems(const char* query, const mkkit::Palette::Add& add);
    const Report* selectedReport() const;
    void showFolder();
    void copyInfo(const Report& report);
    void runAll();
    void stopRuns();
    mkkit::Shell m_shell;
    bool m_listFocused = false; // Enter and Delete act on the focused report list

    // Flat square icon button with its name in the tooltip (engine docs/TOOL_DESIGN.md section 1); the name as the label without the icon font
    bool iconButton(const char* glyph, const char* name, const char* about = nullptr); // about: what it does, or why it is off
    // Panel tab title "glyph  Name###Name" (engine docs/TOOL_DESIGN.md section 1 "Panel tabs")
    std::string panelTitle(const char* glyph, const char* name) const;
    // Language icon at the right end of the menu bar: the languages by their own names (engine docs/TOOL_DESIGN.md section 4 "Language")
    void drawLanguageButton();
    bool useProject(const std::string& directory);
    void browse();                          // the folder dialog
    void takePick(mkkit::ProjectPick pick); // from the start screen or the project menu
    void drawStart();
    void drawStatusBar();
    void refresh();
    void openFile();    // m_fileArg into the list of the project just opened
    void takeLoaded();  // what m_loader has read since the last frame
    void select(int index);
    void drawMenu();
    void layoutDocks(unsigned dockspace);
    void drawReportsPanel();
    void drawTestsPanel();
    void drawDetailPanel();
    void drawNotices();
    bool shown(const Report& report) const; // passes the kind chips and the search field
    void drawList();
    void drawDetail();
    void drawDeletePopup();
    void openInEditor(const Report& report);
    // Tests page: the project's scenario tests and mp_test (mkkit/Jobs.h runs them one at a time)
    void drawTests();
    void drawTestDetail();
    void refreshScenarios();
    void runScenario(const std::string& file, bool updateExpected);
    void runMpTest();
    std::string startRun(std::string label, std::vector<std::string> args, unsigned timeoutSeconds); // the run's own name
    void saveAsScenario(const Report& report);
    void pollJobs();
    void checkBuild(double dt); // is the build older than the code? (m_changedSource)
    void exportResults();       // the save dialog for the JUnit file
    void writeResults(std::string path);
    bool hasResults() const;
    bool needBuild(const std::string& exe); // exe "" → status message, true
    void setStatus(const std::string& text, bool error);

    Project m_project;
    mkcontract::ProjectInfo m_info; // the same project for the picker (its icon and name)
    std::vector<mkcontract::ProjectInfo> m_known; // the suite's projects, for the command palette
    mkkit::ProjectPicker m_picker;
    mkkit::ProjectIcons m_icons;
    bool m_remember = false; // opened projects join the suite's recent list (not in a --frames run)
    std::mutex m_dialogMutex; // the folder dialog answers on any thread
    std::string m_dialogResult;
    std::string m_exportPath; // from the save dialog
    std::string m_folder; // game folder of m_project
    std::vector<Report> m_reports;
    std::string m_listKey; // file names + sizes at the last refresh (rescanned when it changes)
    double m_sinceScan = 0.0;
    std::vector<CrashGroup> m_same; // per report (Reports.h crashGroups)
    std::unordered_map<std::string, size_t> m_byPath; // index in m_reports
    Loader m_loader;
    bool m_loading = false;
    std::string m_fileArg;        // --file until a project is open
    std::optional<Entry> m_file;  // that file, first in the list unless it is one of the game's own
    bool m_selectFile = false;
    std::string m_openWhenLoaded; // double-clicked before it was read
    int m_selected = -1;
    std::string m_selectName;

    bool m_showBug = true, m_showCrash = true, m_showReplay = true;
    bool m_groupCrashes = true; // a crash that came several times is one row, its newest report
    char m_search[128] = {};
    char m_logFilter[128] = {};

    SDL_Texture* m_shot = nullptr;
    float m_shotW = 0, m_shotH = 0;
    bool m_shotWaiting = false; // the picked report's screenshot is still being read
    bool m_confirmDelete = false;

    bool m_testsPage = false;                        // the detail panel shows the picked test, else the picked report
    bool m_reportsVisible = true, m_testsVisible = false;
    bool m_selectTests = false;                      // bring the Tests panel forward next frame
    std::vector<std::string> m_scenarios;            // full paths
    std::map<std::string, ScenarioResult> m_results; // by path
    std::map<std::string, std::string> m_scenarioRuns; // name of the run (startRun) → scenario path
    std::string m_mpRun;                             // the same for mp_test, "" when it isn't running
    unsigned m_runs = 0;                             // started so far
    MpTestResult m_mp;
    int m_mpClients = 3, m_mpTicks = 900;
    std::string m_testSelected; // scenario path, "mp_test", or ""
    mkkit::Jobs m_jobs;
    struct BuildCheck {
        std::string project, changed;
    };
    std::future<BuildCheck> m_buildCheck; // walks the sources, so not on this thread
    double m_sinceBuildCheck = 1e9;
    std::string m_changedSource; // a source file newer than the build, "" if none

    mkkit::Notices m_notices; // what just happened, bottom right (a failure stays until closed)
    double m_busySince = -1.0; // when the runner's current batch began
    bool m_layoutDone = false, m_layoutReset = false, m_focusSearch = false;
    bool m_quit = false;
};

} // namespace mkqa::tool
