#pragma once

// What MkQA reads: a game's bug reports, crash reports and replays in the per-game user folder. No window/ImGui (tests/QaTests.cpp).
// Connects to the engine only through files (engine docs: "Bug report bundles", "Crash reports", "Saving replays"):
//   <game folder>/bugreports/<YYYY-MM-DD_HH-MM[-n]>.zip   info.txt, log.txt, screenshot.png, replay.rec (absent outside a match)
//   <game folder>/crash/<YYYY-MM-DD_HH-MM[-n]>.zip        info.txt, crash.txt, log.txt, crash.dmp, replay.rec
//   <game folder>/replays/<YYYY-MM-DD_HH-MM[-n]>.rec      input recording "MKINPUT1"
//   <game folder>/desync/desync_<seed>_t<tick>_p<player>.txt   desync dumps (Desync.h), during development in <project>/build/desync
//   <game folder> = <user data folder>/<name line of mealkit.project>  (Windows %LOCALAPPDATA%)
#include "mkqa/Desync.h"
#include "mkqa/Symbols.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace mkqa {

// Zip files as the engine writes them (stored) and as other programs pack them again (deflate). Encrypted ones and other methods are refused
struct ZipEntry {
    std::string name;
    std::vector<uint8_t> data;
    bool compressed = false;
};
bool readZip(const std::string& path, std::vector<ZipEntry>& out, std::string& error);
// The files of a report's zip by their plain names, also when they were packed again inside a folder ("2026-10-28_13-53/info.txt").
// repacked: the engine can't read the zip as it is (editorFile)
bool readReportFiles(const std::string& path, std::vector<ZipEntry>& out, bool& repacked, std::string& error);

// Header of an input recording (engine game/InputRecord.cpp, versions 1-3)
struct Recording {
    bool valid = false;
    uint32_t version = 0;
    uint32_t players = 0;
    uint64_t seed = 0;
    uint64_t contentHash = 0;
    uint32_t ticks = 0; // whole ticks in the file
    std::string error;
};
Recording readRecording(const std::vector<uint8_t>& bytes);

enum class Kind { Bug, Crash, Replay, Desync };
const char* kindName(Kind kind); // "bug", "crash", "replay", "desync"

// One file in the list
struct Entry {
    Kind kind = Kind::Bug;
    std::string path;
    std::string name;  // file name without extension ("2026-10-28_13-53-2")
    std::string stamp; // "2026-10-28 13:53" ("" if the name isn't a stamp)
    uint64_t bytes = 0;
    std::vector<std::string> parts; // of a desync: the dump of every player there is one of, path is the first
    std::string from;  // whose it is, in a shared folder ("dana@PC-7"); "" on this PC
};
std::string stampOf(const std::string& name); // "2026-10-28_13-53-2" → "2026-10-28 13:53", "" for other names
void sortEntries(std::vector<Entry>& entries); // newest first
// Every report and replay of the game folder, newest first (by name stamp, then -n; a desync by its files' time). project: its build/desync too
std::vector<Entry> listEntries(const std::string& gameFolder, const std::string& project = {});
// The dumps of one desync are one entry, whichever PC each is from. Before sortEntries
void joinDesyncs(std::vector<Entry>& entries);
std::string timeStamp(const std::string& file); // when it was written, like a name's stamp: "2026-10-28 13:53"
// One file from anywhere (--file): a .rec is a replay, a .zip a crash report when it holds crash.txt, else a bug report
bool fileEntry(const std::string& path, Entry& out, std::string& error);

struct Report {
    Entry entry;
    bool loaded = false; // loadReport ran (a broken file too); before that only entry is filled
    std::vector<std::pair<std::string, std::string>> info; // info.txt "key = value" lines in order
    std::string header;                                    // first # line of info.txt ("MealKit bug report")
    std::string log;
    std::string crash;                    // crash.txt
    std::vector<uint8_t> screenshot;      // PNG
    bool hasScreenshot = false;           // stays when the screenshot's bytes are dropped
    bool repacked = false;                // readReportFiles
    bool hasDump = false;                 // crash.dmp
    uint64_t dumpBytes = 0;
    Recording recording;                  // replay.rec, or the .rec file itself
    std::string error;                    // why it couldn't be read (the rest stays empty)
    std::string crashReason; // "c0000005", "signal 11"
    CrashStack stack;        // of crash.txt; its functions after resolveCrash
    std::string stackProblem; // why there are no functions, "" when there are
    std::string crashSite; // a crash's reason and place: "signal 11 at World::step (World.cpp:12)", "c0000005 at Game.exe+0x1a2b", "signal 6: Assertion failed: ..."
    std::string crashKey;  // equal for reports of the same crash; "" when the report doesn't say enough to compare it

    std::vector<DesyncDump> dumps; // of a desync, by player
    DesyncDiff desync;
    std::string desyncSite; // "slots[1].falls at tick 812"

    std::string value(const std::string& key) const; // info value, "" if absent
    // Text for pasting into an issue tracker: file, header, info lines, crash.txt
    std::string summaryText() const;
};
bool loadReport(const Entry& entry, Report& out);
// Functions and lines for the call stack of a crash, and with them its place and key. Runs a program the first time a build is seen
void resolveCrash(Report& report, const SymbolSource& symbols);
// crash.dmp in a folder of its own with the program and its symbols beside it, where a debugger looks for them: the path to open
bool dumpForDebugger(const Report& report, const SymbolSource& symbols, std::string& path, std::string& error);

// The list for the folder's entries now: a report of old whose file didn't change (path and size) moves over, the others are still to load
std::vector<Report> keepLoaded(const std::vector<Entry>& entries, std::vector<Report>&& old);

// Where a minidump's exception is, from its exception and module streams. The offset in the module stays the same from run to run
// (the address doesn't: Windows loads a program elsewhere each time), and stamp tells builds apart
struct DumpSite {
    std::string module; // path as in the dump, "" when no module holds the address
    uint64_t offset = 0;
    uint32_t stamp = 0; // the module's link time or hash
    uint32_t code = 0;  // exception code
};
bool readDumpSite(const std::vector<uint8_t>& dump, DumpSite& out);

// The recording of the match a desync happened in, by its seed: the newest that reaches the tick, npos when there is none
size_t recordingOf(const std::vector<Report>& reports, const Report& desync);

// The reports of the same crash as reports[index], itself included, in list order (newest first)
std::vector<size_t> sameCrash(const std::vector<Report>& reports, size_t index);
// The same for every report at once: per report, the newest report of its crash and how many there are
struct CrashGroup {
    size_t newest = 0;
    size_t count = 1;
};
std::vector<CrashGroup> crashGroups(const std::vector<Report>& reports);

// mealkit.project of a project folder
struct Project {
    std::string directory;
    std::string name;     // "" → the engine uses "MealKitGame"
    std::string engine;   // engine line, else the engine the folder is in, else the folder itself
    uint32_t tickRate = 30;
    bool valid = false;
};
bool readProject(const std::string& directory, Project& out);

// The engine's per-game folder: <user data folder>/<name or MealKitGame> (Windows %LOCALAPPDATA%, macOS ~/Library/Application Support,
// other $XDG_DATA_HOME or ~/.local/share). MEALKIT_GAME_DIR replaces the whole path (tests)
std::string gameFolder(const std::string& name);
// The file a host names with --file: relative to the project's assets/ (tool contract), else to the project (tests/x.rec) or the working folder.
// "" when there is none
std::string resolveFile(const Project& project, const std::string& file);
// The project folder a file is in ("" if none)
std::string projectAbove(const std::string& file);
// Built editor of an engine folder (build/<os>/Editor/bin/MkEditor[.exe], or build/Editor/bin in older engines), "" if not built
std::string editorExe(const std::string& engineDirectory);
// The file to give the editor: the report itself, or a copy in the temp folder that the engine can read when it was packed again
bool editorFile(const Report& report, std::string& path, std::string& error);
// Command line that opens the report/replay in the editor. It plays to the report's tick and pauses; with a tick it is there at once
std::vector<std::string> editorReplayArgs(const std::string& editor, const Project& project, const std::string& file, uint32_t tick = 0);
std::string engineVersion(const Project& project); // "0.9.75", "" when the folder doesn't say
bool opensAtTick(const Project& project); // the engine's editor can do that (0.9.75)

} // namespace mkqa
