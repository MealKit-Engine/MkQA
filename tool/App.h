#pragma once

// MkQA screen: docked panels - the game's reports, its tests, checklists and the history of results on the left (tabs), the chosen report or
// test on the right. App.cpp has the frame, AppReports.cpp and AppTests.cpp the panels; window/fonts/loop are in main.cpp.
#include "Loader.h"
#include "mkqa/Coverage.h"
#include "mkqa/Health.h"
#include "mkqa/Mute.h"
#include "mkqa/History.h"
#include "mkqa/Reports.h"
#include "mkqa/Runner.h"
#include "mkqa/Triage.h"

#include <mkkit/AssetPicker.h>
#include <mkkit/FileDialog.h>
#include <mkkit/Jobs.h>
#include <mkkit/ProjectIcons.h>
#include <mkkit/Projects.h>
#include <mkkit/Shell.h>
#include <mkkit/Status.h>

#include <map>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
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
    void finishLoading(); // waits for the list and the reports being read (--command, --frames)
    mkkit::Shell& shell() { return m_shell; } // command line --command, --palette
    void showCrash(const std::string& report); // of MkQA itself, the last time it ran (mkkit/CrashNotice.h)
    void showTests(const std::string& id) { m_selectTests = true, m_testSelected = id; } // --tests, with --select a test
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
    void refresh();   // looks at the folders again, on another thread
    void takeScan();  // what that found
    void openFile();    // m_fileArg into the list of the project just opened
    void takeLoaded();  // what m_loader has read since the last frame
    void select(int index);
    void drawMenu();
    void layoutDocks(unsigned dockspace);
    void drawNotices();
    void drawDetailPanel();

    // Reports (AppReports.cpp)
    struct Scan {
        std::string project;
        std::vector<Entry> entries, shared; // shared: of the shared folder, looked at less often
        std::unordered_map<std::string, Triage> triage;
    };
    void applyScan(Scan scan);
    void decide(); // m_decided from m_triage
    void drawReportsPanel();
    bool shown(const Report& report) const; // passes the kind chips and the search field
    void drawList();
    void drawDetail();
    void drawTriage(const Report& report);
    size_t triageTarget() const; // the report whose file takes a change: the newest of those that say something about the selected crash
    void change(const std::function<void(Triage&)>& change);
    void drawDeletePopup();
    void drawIssuePopup();
    void startIssue(const Report& report);
    void openInEditor(const Report& report, uint32_t tick = 0); // of a desync: the recording of its match
    const Report* playable(const Report& report) const; // the report whose recording that is, nullptr when there is none
    void drawOpenAtTick(const Report& report);
    void startEditor(const std::string& recording, uint32_t tick, const std::string& name); // plays it there, paused at the tick
    // A failed scenario, in the editor at the tick of its failing check. A test the bot plays is run once more first, to record it
    void openTestAtTick(const TestItem& item, uint32_t tick);
    void takeRecording();
    void drawDesync(const Report& report);
    void openDump(const Report& report);
    void share(const Report& report);

    // Tests (AppTests.cpp)
    void drawTestsPanel();
    void drawTests();
    void drawRunSettings();
    void drawRandom();
    void drawMpTest();
    void drawTestDetail();
    void drawChecks(const TestItem& item);
    void drawFieldPicker(ScenarioCheck& check, bool& changed);
    void drawTestHistory(const std::string& id);
    // The other two kinds of tests (AppTestKinds.cpp)
    void drawPerformance(const TestItem& item);
    void drawFrames(const std::string& run);
    void drawPicture(const TestItem& item);
    void drawNewTest(); // the button and its popup
    void acceptNumbers(const TestItem& item);
    void approvePictures(const std::vector<TestItem>& items);
    std::vector<TestItem> unapproved() const; // the shown picture tests whose last run drew something else than the approved picture
    void dropPictures();
    void drawChecklistsPanel();
    void drawHistoryPanel();
    void drawHealth(); // reports and crash places by game version
    void drawCoverage();
    void startCoverageRun();
    // Building the game and looking for the change that broke a test, one at a time in the background (mkkit/Jobs.h)
    void startBuild(std::vector<TestItem> then); // then: the tests to run when it worked
    void startBisect(const std::string& test, bool engine);
    void pollJob();
    void installTool(const std::string& manager, const std::string& name);
    std::string m_installing;
    void drawBuildOffer(); // run asked for, nothing built yet: [Build and Run]
    bool needsGame(const std::vector<TestItem>& items) const;
    void drawBuildLog();   // what the build script printed, while it runs and after
    std::string buildLogText() const;
    std::string lastBuildLine() const;
    void drawMute(const TestResult& result);
    const Muted* muted(const std::string& test) const;
    void refreshTests(); // the scenarios, their tags and the checklists
    void refreshHistory();
    const TestItem* selectedTest() const; // nullptr for mp_test and random input
    std::vector<TestItem> shownTests() const;
    void run(const std::vector<TestItem>& items); // builds first when that is asked for
    void runBuilt(const std::vector<TestItem>& items);
    void runSelected();
    void runRandom();
    void runMpTest();
    void updateExpected(const std::string& file);
    void startTasks(std::vector<RunTask> tasks);
    void stopRuns();
    void pollRuns();
    void saveAsScenario(const Report& report);
    void editScenario(const std::function<void(ScenarioDoc&)>& edit); // the selected one: written at once, with undo
    void stepScenario(bool back);
    void readFields(uint32_t tick);
    void checkBuild(double dt); // is the build older than the code? (m_changedSource)
    void exportResults();       // the save dialog for the JUnit file
    void exportHistory();       // the same for the HTML report
    void writeResults(std::string path);
    void writeHistory(std::string path);
    bool hasResults() const;
    bool needBuild(const std::string& exe); // exe "" → status message, true
    std::string testExe();
    void setStatus(const std::string& text, bool error);

    Project m_project;
    mkcontract::ProjectInfo m_info; // the same project for the picker (its icon and name)
    std::vector<mkcontract::ProjectInfo> m_known; // the suite's projects, for the command palette
    mkkit::ProjectPicker m_picker;
    mkkit::ProjectIcons m_icons;
    bool m_remember = false; // opened projects join the suite's recent list (not in a --frames run)
    mkkit::FileDialog m_openProject, m_pickShared, m_attach, m_saveResults, m_saveHistory;
    std::string m_attachTo;                  // the report the file is for
    std::string m_folder; // game folder of m_project
    std::vector<Report> m_reports;
    std::string m_listKey; // file names + sizes at the last refresh (rescanned when it changes)
    double m_sinceScan = 0.0, m_sinceShared = 1e9;
    std::future<Scan> m_scan;
    bool m_scanned = false;             // the first look at this project's folders is done
    bool m_rescan = false, m_dropScan = false; // look again after the running scan; its triage is older than a change made here
    std::vector<Entry> m_sharedEntries;
    QaSettings m_settings;
    std::vector<Triage> m_triage;       // per report
    std::vector<GroupTriage> m_decided; // per report
    struct TriageEdit {
        std::string path, changed; // what the fields were filled from
        Triage fields;
        std::vector<std::string> files; // attached, looked at once a second
        double filesRead = -1.0;
    } m_edit;
    struct Issue {
        bool open = false;
        Entry entry;
        std::string title, body, error;
        std::future<std::pair<bool, std::string>> made; // by gh: worked, and the address or what it said
    } m_issue;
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

    bool m_showBug = true, m_showCrash = true, m_showReplay = true, m_showDesync = true;
    bool m_opensAtTick = false; // the engine's editor can
    int m_openTick = 0;         // of the picked report
    std::string m_openTickOf;   // that report's path
    char m_desyncFilter[128] = {};
    bool m_showDone = true;     // reports that are fixed or closed
    bool m_groupCrashes = true; // a crash that came several times is one row, its newest report
    char m_search[128] = {};
    char m_logFilter[128] = {};

    SDL_Texture* m_shot = nullptr;
    float m_shotW = 0, m_shotH = 0;
    bool m_shotWaiting = false; // the picked report's screenshot is still being read
    bool m_confirmDelete = false;

    bool m_testsPage = false;                        // the detail panel shows the picked test, else the picked report
    enum class DetailNote { None, Checklists, History }; // those tabs have nothing of their own to show there until something is picked
    DetailNote m_detailNote = DetailNote::None;
    bool m_reportsVisible = true, m_testsVisible = false;
    bool m_selectTests = false;                      // bring the Tests panel forward next frame
    std::vector<TestItem> m_items;                   // the scenarios and their variants
    std::string m_itemsKey;                          // files and times m_items was read from
    std::map<std::string, TestResult> m_results;     // by id
    std::vector<std::string> m_others;               // ids of m_results that aren't scenarios: random input, mp_test
    struct Kept {
        std::string build, date;
        bool older = false; // of another build than the one that is built now
    };
    std::map<std::string, Kept> m_kept; // results in m_results that come from the build history, not from a run of this session
    std::string m_testSelected;                      // an id, or ""
    std::string m_testFilter;                        // "", "suite <name>" or "tag <name>"
    char m_testSearch[128] = {};
    Runner m_runner;
    std::vector<TestResult> m_finished; // of the runs since the runner was last idle: kept together when it is again
    std::vector<std::string> m_updating; // scenarios whose checks are being rewritten: that says nothing about the build
    int m_jobs = 0, m_retries = 0, m_repeat = 1, m_soakMinutes = 0;
    bool m_memoryCheck = false;      // scenarios and random input with the memory-checked build
    bool m_checkedResults = false;   // the runs going on used it: their results aren't kept
    int m_randomRuns = 10, m_randomPlayers = 1, m_randomTicks = 1800, m_randomSeed = 1;
    std::string m_randomScene;
    std::string m_mpClients = "3", m_mpLag = "0", m_mpJitter = "0", m_mpLoss = "0";
    int m_mpTicks = 900;
    struct ScenarioEdit {
        std::string file, text; // as it is on disk
        std::vector<std::string> undo, redo;
        ScenarioCheck added;    // the row for a new check
    } m_scenario;
    struct Recorded {
        std::string project, file, name; // file "": the run left no recording
        uint32_t tick = 0;
    };
    std::future<Recorded> m_recording;
    struct Fields : StateFields {
        std::string key; // game, seed, scene, recording and tick they are of
    } m_fields;
    std::future<Fields> m_fieldsRead;
    std::string m_fieldsAsked;
    char m_fieldSearch[128] = {};
    std::vector<PerfTest> m_perfTests; // of qa/performance.txt
    std::vector<Shot> m_shots;         // of tests/golden/shots.txt
    std::vector<std::string> m_testProblems; // lines of the two that can't be read
    struct PictureView {
        std::string id;
        long long stamp = 0; // of its files, to see that they changed
        double looked = -1.0;
        struct Layer {
            SDL_Texture* texture = nullptr;
            float width = 0.0f, height = 0.0f;
        } approved, drawn, difference;
        int mode = 0; // side by side, slider, difference
        float split = 0.5f;
    } m_view;
    struct NewTest {
        int kind = 4; // the game at a tick, its menus, a scene, performance, gameplay (a scenario)
        std::string name, scene, when = "2s", press, camera = "0 3 -8 0 0", length = "5s", recording;
        int seed = 1;
        int frame = 120;
        std::string error;
    } m_new;
    mkkit::AssetPicker m_scenes; // the project's scenes, for the scene fields
    std::vector<BuildRecord> m_builds; // the results kept so far
    std::map<std::string, TestChange> m_changes; // of the newest build of this system
    std::vector<Checklist> m_checklists;
    std::vector<CheckRecord> m_records; // of the shown checklist
    std::string m_checklist, m_checkNote, m_checkNoteItem, m_newChecklist;
    struct BuildCheck {
        std::string project, changed;
    };
    std::future<BuildCheck> m_buildCheck; // walks the sources, so not on this thread
    double m_sinceBuildCheck = 1e9;
    std::string m_changedSource; // a source file newer than the build, "" if none

    mkkit::Notices m_notices; // what just happened, bottom right (a failure stays until closed)
    double m_busySince = -1.0; // when the runs going on now began
    bool m_layoutDone = false, m_layoutReset = false, m_focusSearch = false;
    bool m_quit = false;
    mkkit::Jobs m_job;
    std::string m_jobProject;          // the project the job is for
    std::vector<TestItem> m_afterBuild;
    bool m_buildFirst = false;         // build before every run
    struct BuildLog {
        std::mutex mutex;
        std::string text, last;
    };
    std::shared_ptr<BuildLog> m_buildLog; // of the last build of this project; the job's thread writes it
    bool m_showBuildLog = false;
    std::vector<TestItem> m_offerBuild; // the run that waits for [Build and Run]
    std::string m_bisectTest, m_bisectOutput; // of the last search
    std::vector<Muted> m_muted;        // qa/muted.txt
    std::string m_today;
    char m_muteWhy[256] = {};
    int m_muteDays = 14;
    std::string m_framesKey;           // the frame times file read, and when it was written
    std::vector<float> m_frames;
    std::vector<size_t> m_hitches;
    std::vector<HitchBlame> m_blames; // what took the time in each of them
    Coverage m_coverage;
    bool m_coverageRead = false;
    std::string m_coverageOutput;
    std::vector<VersionHealth> m_health;
    std::string m_healthKey;           // what it was counted from
};

} // namespace mkqa::tool
