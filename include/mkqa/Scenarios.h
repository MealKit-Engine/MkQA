#pragma once

// Scenario tests as a document that can be edited, with tags and variants, and the project's manual checklists. No window/ImGui.
// The format is the engine's (game/Scenario.h): "seed", "scene", "inputs", "ticks" and "tick <n|Ns> <path> <op> <value>" lines. The engine
// refuses lines it doesn't know, so what only MkQA reads is written as a comment:
//   #@ tags smoke slow            picked by "--tag" and by the suites of qa/settings.txt
//   #@ param seed 1 2 3           one run per value (seed, scene, ticks or inputs); several params: every combination
// Everything else in the file (comments, order, spaces) stays as it is when a line changes.
#include "mkqa/Reports.h"
#include "mkqa/Triage.h"

#include <mkcontract/Write.h>

#include <string>
#include <utility>
#include <vector>

namespace mkqa {

struct ScenarioCheck {
    std::string when = "0"; // "300", "2.9s"
    std::string path, op = "==", value;
};
inline constexpr const char* kScenarioOps[] = {"==", "!=", "<", "<=", ">", ">="};
// "" when the engine can read it, else what is wrong with it
std::string checkProblem(const ScenarioCheck& check);
bool isTime(const std::string& when);                        // "300", "2.9s"
uint32_t tickOf(const std::string& when, uint32_t tickRate); // of such a text

class ScenarioDoc {
public:
    static ScenarioDoc parse(const std::string& text);
    std::string text() const;

    // "seed", "scene", "inputs", "ticks": "" when the file doesn't say
    std::string value(const std::string& key) const;
    void setValue(const std::string& key, const std::string& value); // "" takes the line out

    struct Check {
        size_t line = 0;
        ScenarioCheck check;
    };
    std::vector<Check> checks() const;
    void setCheck(size_t line, const ScenarioCheck& check);
    void addCheck(const ScenarioCheck& check);
    void removeLine(size_t line);

    std::vector<std::string> tags() const;
    void setTags(const std::vector<std::string>& tags);
    struct Param {
        std::string key;
        std::vector<std::string> values;
    };
    std::vector<Param> params() const;
    void setParam(const std::string& key, const std::vector<std::string>& values); // no values: takes it out

    // Lines the engine would refuse: "line 4: unknown key"
    std::vector<std::string> problems() const;

private:
    size_t find(const std::string& key) const; // line of a "key value" line, npos when there is none
    void insertHead(const std::string& line);  // below the comment at the top and the other settings
    std::vector<std::string> m_lines;
    std::string m_end = "\n";
};

// One thing to run: a scenario, or one variant of it; a run of qa/performance.txt (Performance.h); a shot of tests/golden/shots.txt (Pictures.h); a folder of old saves under tests/saves;
// the game's screens, laid out by MkUI
enum class TestKind { Scenario, Performance, Picture, Save, Screens };
struct TestItem {
    std::string file; // the scenario of the project, or the file that names the run or the shot
    std::string id;   // "bot_falls", "bot_falls [seed 2]", "performance arena", "picture menu": the name in results
    std::vector<std::pair<std::string, std::string>> values; // of a variant
    std::vector<std::string> tags; // "performance" and "picture" for the kinds of that name
    TestKind kind = TestKind::Scenario;
    std::string name;   // of the run or the shot
    std::string backend; // of a picture: "" the usual one, "vulkan" the same shot with a second build
};
std::vector<TestItem> testItems(const std::vector<std::string>& scenarios);
std::vector<TestItem> projectTests(const Project& project); // all five kinds
// tests/saves/<case>/*.save: saves kept from earlier versions of the game, which the game must still load. The files of one case, by name
std::vector<std::string> saveFiles(const std::string& caseFolder);
inline constexpr size_t kMaxVariants = 256; // of one scenario; more are left out

// Tags as they are asked for: "smoke" or "net" is enough, "-slow" keeps out. None: everything
bool tagsMatch(const std::vector<std::string>& tags, const std::vector<std::string>& wanted);

// The file to run for an item: the scenario itself, or a copy in folder with the variant's values. "" and error when it can't be written
std::string scenarioToRun(const TestItem& item, const std::string& folder, std::string& error);
std::string workFolder(const Project& project); // <build root>/build/mkqa: files MkQA makes for its runs

// What is wrong with the text of tests/<file> before --write puts it there (mkcontract/Write.h): lines the engine refuses, no checks, a recording
// that isn't there; as warnings a scene that isn't in the assets and checks after the end of the run
std::vector<mkcontract::Finding> writeFindings(const Project& project, const std::string& file, const std::string& text);

// file as a path from folder, with /: the engine looks for a recording beside the scenario and always puts that folder in front. "": another drive
std::string pathFrom(const std::string& folder, const std::string& file);

// The fields a check can name, with their values, from the game itself (readStateFields in Runner.h runs it): "<game>_headless --exit-tick N --query"
std::vector<std::string> fieldArgs(const std::string& headless, const ScenarioDoc& doc, uint32_t tick);
std::vector<std::pair<std::string, std::string>> parseFields(const std::string& output);

// What people check by hand: <project>/qa/checklists/<name>.txt with "# title", "## section" and "- item" lines. Who found what in which
// build is added to <name>.results beside it, a line per answer, so it merges in version control
struct Checklist {
    std::string file, name, title;
    struct Item {
        std::string section, text;
    };
    std::vector<Item> items;
};
struct CheckRecord {
    std::string date, build, who, result, item, note; // result: "pass", "fail", "skip"
};
std::vector<Checklist> readChecklists(const Project& project);
std::vector<CheckRecord> readCheckRecords(const Checklist& list); // oldest first
bool addCheckRecord(const Checklist& list, CheckRecord record, std::string& error); // an empty date is now
// The last answer to an item in a build ("" any build), nullptr when there is none
const CheckRecord* lastRecord(const std::vector<CheckRecord>& records, const std::string& item, const std::string& build);
bool writeNewChecklist(const Project& project, const std::string& name, std::string& path, std::string& error); // with an example to change

} // namespace mkqa
