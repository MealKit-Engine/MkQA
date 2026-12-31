#include "mkqa/Scenarios.h"

#include "mkqa/Performance.h"
#include "mkqa/Pictures.h"

#include "mkqa/Tests.h"

#include <mkcontract/Files.h>
#include <mkcontract/Write.h>
#include <mkcontract/Text.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>

namespace fs = std::filesystem;

namespace mkqa {
namespace {

constexpr const char* kSettings[] = {"seed", "scene", "inputs", "ticks"};

bool isSetting(const std::string& key) { return std::find(std::begin(kSettings), std::end(kSettings), key) != std::end(kSettings); }

// The first word of a line that isn't empty or a comment, and what follows it
bool keyOf(const std::string& raw, std::string& key, std::string& rest) {
    const std::string line = mkcontract::trim(raw);
    if (line.empty() || line[0] == '#') return false;
    const size_t space = line.find_first_of(" \t");
    key = line.substr(0, space);
    rest = space == std::string::npos ? std::string() : mkcontract::trim(line.substr(space + 1));
    return true;
}

// "#@ tags a b" → {"tags", "a", "b"}
std::vector<std::string> noteWords(const std::string& raw) {
    const std::string line = mkcontract::trim(raw);
    return line.rfind("#@", 0) == 0 ? mkcontract::splitWords(line.substr(2)) : std::vector<std::string>();
}

bool readCheck(const std::string& rest, ScenarioCheck& out) {
    size_t at = 0;
    const auto word = [&] {
        at = rest.find_first_not_of(" \t", at);
        if (at == std::string::npos) return std::string();
        const size_t end = std::min(rest.find_first_of(" \t", at), rest.size());
        const std::string w = rest.substr(at, end - at);
        at = end;
        return w;
    };
    out.when = word(), out.path = at == std::string::npos ? "" : word(), out.op = at == std::string::npos ? "" : word();
    out.value = at == std::string::npos ? "" : mkcontract::trim(rest.substr(at));
    return !out.op.empty();
}

std::string checkLine(const ScenarioCheck& c) { return "tick " + c.when + " " + c.path + " " + c.op + " " + c.value; }

bool isNumber(const std::string& s) { return !s.empty() && s.find_first_not_of("0123456789") == std::string::npos; }

std::string joined(const std::vector<std::string>& words) {
    std::string out;
    for (const std::string& w : words) out += " " + w;
    return out;
}

std::string fileSafe(std::string s) {
    for (char& c : s)
        if (std::string("<>:\"/\\|?* []").find(c) != std::string::npos) c = '-';
    return s;
}

} // namespace

bool isTime(const std::string& text) {
    std::string when = text;
    if (when.empty() || when.back() != 's') return isNumber(when);
    char* end = nullptr;
    when.pop_back();
    const float seconds = std::strtof(when.c_str(), &end);
    return !when.empty() && !*end && seconds >= 0.0f;
}
uint32_t tickOf(const std::string& when, uint32_t tickRate) {
    const double at = std::max(0.0, std::strtod(when.c_str(), nullptr));
    return static_cast<uint32_t>(when.ends_with('s') ? std::round(at * tickRate) : at);
}

std::string checkProblem(const ScenarioCheck& c) {
    if (!isTime(c.when)) return "the time is a tick (300) or seconds (2.5s)";
    if (c.path.empty() || c.path.find_first_of(" \t") != std::string::npos) return "no field";
    if (std::find(std::begin(kScenarioOps), std::end(kScenarioOps), c.op) == std::end(kScenarioOps)) return "unknown comparison";
    if (mkcontract::trim(c.value).empty()) return "no value";
    return {};
}

ScenarioDoc ScenarioDoc::parse(const std::string& text) {
    ScenarioDoc d;
    if (text.find("\r\n") != std::string::npos) d.m_end = "\r\n";
    for (size_t at = 0; at < text.size();) {
        const size_t end = std::min(text.find('\n', at), text.size());
        std::string line = text.substr(at, end - at);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        d.m_lines.push_back(std::move(line));
        at = end + 1;
    }
    return d;
}

std::string ScenarioDoc::text() const {
    std::string out;
    for (const std::string& l : m_lines) out += l + m_end;
    return out;
}

size_t ScenarioDoc::find(const std::string& key) const {
    size_t found = std::string::npos; // the engine takes the last one
    for (size_t i = 0; i < m_lines.size(); ++i) {
        std::string k, rest;
        if (keyOf(m_lines[i], k, rest) && k == key) found = i;
    }
    return found;
}

std::string ScenarioDoc::value(const std::string& key) const {
    const size_t at = find(key);
    std::string k, rest;
    if (at != std::string::npos) keyOf(m_lines[at], k, rest);
    return rest;
}

void ScenarioDoc::insertHead(const std::string& line) {
    size_t at = 0;
    while (at < m_lines.size() && !m_lines[at].empty() && m_lines[at][0] == '#') ++at;
    for (const char* key : kSettings)
        if (const size_t i = find(key); i != std::string::npos) at = std::max(at, i + 1);
    m_lines.insert(m_lines.begin() + static_cast<std::ptrdiff_t>(at), line);
}

void ScenarioDoc::setValue(const std::string& key, const std::string& value) {
    const size_t at = find(key);
    const std::string v = mkcontract::trim(value);
    if (at == std::string::npos) {
        if (!v.empty()) insertHead(key + " " + v);
    } else if (v.empty()) removeLine(at);
    else m_lines[at] = key + " " + v;
}

std::vector<ScenarioDoc::Check> ScenarioDoc::checks() const {
    std::vector<Check> out;
    for (size_t i = 0; i < m_lines.size(); ++i) {
        std::string key, rest;
        ScenarioCheck c;
        if (keyOf(m_lines[i], key, rest) && key == "tick" && readCheck(rest, c)) out.push_back({i, std::move(c)});
    }
    return out;
}

void ScenarioDoc::setCheck(size_t line, const ScenarioCheck& check) {
    if (line < m_lines.size()) m_lines[line] = checkLine(check);
}

void ScenarioDoc::addCheck(const ScenarioCheck& check) {
    const std::vector<Check> all = checks();
    const size_t at = all.empty() ? m_lines.size() : all.back().line + 1;
    m_lines.insert(m_lines.begin() + static_cast<std::ptrdiff_t>(at), checkLine(check));
}

void ScenarioDoc::removeLine(size_t line) {
    if (line < m_lines.size()) m_lines.erase(m_lines.begin() + static_cast<std::ptrdiff_t>(line));
}

std::vector<std::string> ScenarioDoc::tags() const {
    std::vector<std::string> out;
    for (const std::string& l : m_lines) {
        const std::vector<std::string> words = noteWords(l);
        if (words.empty() || words[0] != "tags") continue;
        for (size_t i = 1; i < words.size(); ++i)
            if (std::find(out.begin(), out.end(), words[i]) == out.end()) out.push_back(words[i]);
    }
    return out;
}

void ScenarioDoc::setTags(const std::vector<std::string>& tags) {
    size_t at = std::string::npos;
    for (size_t i = m_lines.size(); i-- > 0;) {
        const std::vector<std::string> words = noteWords(m_lines[i]);
        if (words.empty() || words[0] != "tags") continue;
        removeLine(i);
        at = i;
    }
    if (tags.empty()) return;
    if (at == std::string::npos) insertHead("#@ tags" + joined(tags));
    else m_lines.insert(m_lines.begin() + static_cast<std::ptrdiff_t>(at), "#@ tags" + joined(tags));
}

std::vector<ScenarioDoc::Param> ScenarioDoc::params() const {
    std::vector<Param> out;
    for (const std::string& l : m_lines) {
        const std::vector<std::string> words = noteWords(l);
        if (words.size() < 3 || words[0] != "param" || !isSetting(words[1])) continue;
        std::erase_if(out, [&](const Param& p) { return p.key == words[1]; });
        out.push_back({words[1], {words.begin() + 2, words.end()}});
    }
    return out;
}

void ScenarioDoc::setParam(const std::string& key, const std::vector<std::string>& values) {
    size_t at = std::string::npos;
    for (size_t i = m_lines.size(); i-- > 0;) {
        const std::vector<std::string> words = noteWords(m_lines[i]);
        if (words.size() < 2 || words[0] != "param" || words[1] != key) continue;
        removeLine(i);
        at = i;
    }
    if (values.empty()) return;
    const std::string line = "#@ param " + key + joined(values);
    if (at == std::string::npos) insertHead(line);
    else m_lines.insert(m_lines.begin() + static_cast<std::ptrdiff_t>(at), line);
}

std::vector<std::string> ScenarioDoc::problems() const {
    std::vector<std::string> out;
    for (size_t i = 0; i < m_lines.size(); ++i) {
        const auto bad = [&](const std::string& what) { out.push_back("line " + std::to_string(i + 1) + ": " + what); };
        const std::vector<std::string> words = noteWords(m_lines[i]);
        if (!words.empty() && words[0] != "tags" && (words[0] != "param" || words.size() < 3 || !isSetting(words[1])))
            bad("MkQA reads \"#@ tags <tag> ...\" and \"#@ param seed|scene|inputs|ticks <value> ...\"");
        std::string key, rest;
        if (!keyOf(m_lines[i], key, rest)) continue;
        ScenarioCheck c;
        if (key == "tick") {
            readCheck(rest, c);
            if (const std::string problem = checkProblem(c); !problem.empty()) bad(problem);
        } else if (!isSetting(key)) bad("unknown key " + key);
        else if ((key == "seed" || key == "ticks") && !isNumber(rest)) bad(key + " is a number");
    }
    return out;
}

std::vector<TestItem> testItems(const std::vector<std::string>& scenarios) {
    std::vector<TestItem> out;
    for (const std::string& file : scenarios) {
        std::string text;
        mkcontract::readFile(file, text);
        const ScenarioDoc doc = ScenarioDoc::parse(text);
        const std::string name = mkcontract::utf8Of(mkcontract::pathOf(file).stem());
        std::vector<TestItem> items = {{file, name, {}, doc.tags(), TestKind::Scenario, {}, {}}};
        for (const ScenarioDoc::Param& p : doc.params()) {
            std::vector<TestItem> next;
            for (const TestItem& item : items)
                for (const std::string& v : p.values) {
                    if (next.size() >= kMaxVariants) break;
                    next.push_back(item);
                    next.back().values.emplace_back(p.key, v);
                }
            items = std::move(next);
        }
        for (TestItem& item : items) {
            std::string label;
            for (const auto& [key, v] : item.values) label += (label.empty() ? "" : ", ") + key + " " + v;
            if (!label.empty()) item.id += " [" + label + "]";
            out.push_back(std::move(item));
        }
    }
    return out;
}

std::vector<std::string> saveFiles(const std::string& caseFolder) {
    std::vector<std::string> out;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(mkcontract::pathOf(caseFolder), ec))
        if (entry.is_regular_file(ec) && entry.path().extension() == ".save") out.push_back(mkcontract::utf8Of(entry.path()));
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<TestItem> projectTests(const Project& project) {
    std::vector<TestItem> out = testItems(listScenarios(project));
    for (const PerfTest& t : readPerfTests(project)) out.push_back({perfFile(project), "performance " + t.name, {}, {"performance"}, TestKind::Performance, t.name, {}});
    // Where the Vulkan backend is built beside the usual one (Windows), it has to draw the same
    const bool game = !gameExe(project, "vulkan").empty(), scenes = !sceneRenderer(project, "vulkan").empty();
    for (const Shot& s : readShots(project))
        for (const char* backend : {"", "vulkan"})
            if (!*backend || (s.game ? game : scenes)) out.push_back({shotsFile(project), "picture " + s.name + (*backend ? " [vulkan]" : ""), {}, {"picture"}, TestKind::Picture, s.name, backend});
    std::vector<std::string> cases;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(mkcontract::pathOf(project.directory) / "tests" / "saves", ec))
        if (entry.is_directory(ec)) cases.push_back(mkcontract::utf8Of(entry.path()));
    std::sort(cases.begin(), cases.end());
    for (const std::string& folder : cases) {
        const std::vector<std::string> files = saveFiles(folder);
        if (files.empty()) continue;
        const std::string name = mkcontract::utf8Of(mkcontract::pathOf(folder).filename());
        out.push_back({files.front(), "save " + name, {}, {"save"}, TestKind::Save, name, {}});
    }
    // The screens in every language the game has, and with longer stand-in texts for the ones it will get
    std::vector<std::string> screens;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(mkcontract::pathOf(project.directory) / "assets" / "ui", ec))
        if (entry.is_regular_file(ec) && entry.path().extension() == ".ui") screens.push_back(mkcontract::utf8Of(entry.path()));
    if (!screens.empty()) {
        std::sort(screens.begin(), screens.end());
        out.push_back({screens.front(), "screens", {}, {"screens"}, TestKind::Screens, {}, {}});
        out.push_back({screens.front(), "screens longer text", {}, {"screens"}, TestKind::Screens, "pseudo", {}});
    }
    return out;
}

bool tagsMatch(const std::vector<std::string>& tags, const std::vector<std::string>& wanted) {
    bool asked = false, has = false;
    for (const std::string& w : wanted) {
        const bool out = w.size() > 1 && w[0] == '-';
        const bool there = std::find(tags.begin(), tags.end(), out ? w.substr(1) : w) != tags.end();
        if (out && there) return false;
        if (!out) asked = true, has = has || there;
    }
    return !asked || has;
}

std::string pathFrom(const std::string& folder, const std::string& file) {
    std::error_code ec;
    const fs::path to = fs::absolute(mkcontract::pathOf(folder), ec).lexically_normal();
    std::string way = mkcontract::utf8Of(fs::absolute(mkcontract::pathOf(file), ec).lexically_normal().lexically_relative(to));
    std::replace(way.begin(), way.end(), '\\', '/');
    return way;
}

std::vector<mkcontract::Finding> writeFindings(const Project& project, const std::string& file, const std::string& text) {
    if (!mkcontract::validUtf8(text)) return {{true, 0, "it isn't UTF-8 text"}}; // its names go into paths, which Windows can't make of other bytes
    std::vector<mkcontract::Finding> out;
    const auto lineOf = [](size_t line) { return static_cast<int>(line) + 1; };
    if (file.find('/') != std::string::npos) out.push_back({true, 0, "only the scenarios directly in tests/ are run, not those in a folder there"});
    const ScenarioDoc doc = ScenarioDoc::parse(text);
    for (const std::string& problem : doc.problems()) { // "line 4: ..."
        const size_t colon = problem.find(": ");
        out.push_back({true, std::atoi(problem.c_str() + 5), problem.substr(colon + 2)});
    }
    const std::vector<ScenarioDoc::Check> checks = doc.checks();
    if (checks.empty()) out.push_back({true, 0, "no \"tick <n> <field> <op> <value>\" line: nothing would be checked"});

    // Of the file itself and of its variants
    const std::vector<ScenarioDoc::Param> params = doc.params();
    const auto valuesOf = [&](const std::string& key) {
        std::vector<std::string> values;
        for (const ScenarioDoc::Param& p : params)
            if (p.key == key) values = p.values;
        if (values.empty() && !doc.value(key).empty()) values.push_back(doc.value(key));
        return values;
    };
    const fs::path root = mkcontract::pathOf(project.directory);
    std::error_code ec;
    for (const std::string& inputs : valuesOf("inputs"))
        if (!fs::is_regular_file(root / "tests" / mkcontract::pathOf(inputs), ec)) out.push_back({true, 0, "no recording tests/" + inputs});
    for (const std::string& scene : valuesOf("scene")) {
        fs::path path = root / "assets" / mkcontract::pathOf(scene);
        if (const size_t end = scene.find('/', 8); scene.rfind("modules/", 0) == 0 && end != std::string::npos)
            path = root / mkcontract::pathOf(scene.substr(0, end)) / "assets" / mkcontract::pathOf(scene.substr(end + 1));
        if (!fs::is_regular_file(path, ec)) out.push_back({false, 0, "no scene " + scene + " in the assets"});
    }
    if (const std::vector<std::string> ticks = valuesOf("ticks"); ticks.size() == 1 && isNumber(ticks[0])) {
        const double end = std::strtod(ticks[0].c_str(), nullptr); // 0: to the last check
        for (const ScenarioDoc::Check& c : checks) {
            const double at = std::strtod(c.check.when.c_str(), nullptr);
            const double tick = c.check.when.ends_with('s') ? std::round(at * project.tickRate) : at;
            if (end > 0.0 && tick >= end) out.push_back({false, lineOf(c.line), "never reached: the run ends after " + ticks[0] + " ticks (0 to " + std::to_string(static_cast<long long>(end) - 1) + ")"});
        }
    }
    return out;
}

std::string workFolder(const Project& project) { return mkcontract::utf8Of(mkcontract::pathOf(buildRoot(project)) / "build" / "mkqa"); }

std::string scenarioToRun(const TestItem& item, const std::string& folder, std::string& error) {
    if (item.values.empty()) return item.file;
    std::string text;
    if (!mkcontract::readFile(item.file, text)) {
        error = "cannot read " + item.file;
        return {};
    }
    ScenarioDoc doc = ScenarioDoc::parse(text);
    std::string added; // at the end, so lines keep their numbers and a failure's line is that of the project's file
    for (const auto& [key, v] : item.values) {
        if (doc.value(key).empty()) added += key + " " + v + "\n";
        else doc.setValue(key, v);
    }
    doc = ScenarioDoc::parse(doc.text() + added);
    if (const std::string inputs = doc.value("inputs"); !inputs.empty()) {
        const std::string way = pathFrom(folder, mkcontract::utf8Of(mkcontract::pathOf(item.file).parent_path() / mkcontract::pathOf(inputs)));
        if (way.empty()) {
            error = "the recording is on another drive than " + folder;
            return {};
        }
        doc.setValue("inputs", way);
    }
    const std::string path = mkcontract::utf8Of(mkcontract::pathOf(folder) / mkcontract::pathOf(fileSafe(item.id) + ".scenario"));
    if (mkcontract::writeFile(path, doc.text())) return path;
    error = "cannot write " + path;
    return {};
}

std::vector<std::string> fieldArgs(const std::string& headless, const ScenarioDoc& doc, uint32_t tick) {
    std::vector<std::string> args = {headless, "--exit-tick", std::to_string(tick), "--query"};
    args.push_back("--seed"), args.push_back(doc.value("seed").empty() ? "1" : doc.value("seed"));
    if (const std::string scene = doc.value("scene"); !scene.empty()) args.push_back("--scene"), args.push_back(scene);
    return args;
}

std::vector<std::pair<std::string, std::string>> parseFields(const std::string& output) {
    std::vector<std::pair<std::string, std::string>> out;
    size_t at = output.find("QUERY {");
    if (at == std::string::npos) return out;
    const std::string line = output.substr(at, output.find('\n', at) - at);
    at = line.find("\"state\":{");
    if (at == std::string::npos) return out;
    at += 9;
    // "path":"value", ... with JSON's escapes
    const auto text = [&](std::string& s) {
        s.clear();
        if (at >= line.size() || line[at] != '"') return false;
        for (++at; at < line.size() && line[at] != '"'; ++at) {
            if (line[at] != '\\' || at + 1 == line.size()) {
                s += line[at];
                continue;
            }
            const char c = line[++at];
            if (c == 'n') s += '\n';
            else if (c == 't') s += '\t';
            else if (c == 'u') at += 4; // a control character
            else s += c;
        }
        ++at;
        return true;
    };
    std::string path, value;
    while (text(path) && at < line.size() && line[at] == ':') {
        ++at;
        if (!text(value)) break;
        out.emplace_back(path, value);
        if (at >= line.size() || line[at] != ',') break;
        ++at;
    }
    return out;
}

std::vector<Checklist> readChecklists(const Project& project) {
    std::vector<Checklist> out;
    std::error_code ec;
    for (fs::directory_iterator it(mkcontract::pathOf(qaFolder(project)) / "checklists", ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().extension() != ".txt") continue;
        Checklist list;
        list.file = mkcontract::utf8Of(it->path());
        list.name = list.title = mkcontract::utf8Of(it->path().stem());
        std::string text, section;
        mkcontract::readFile(list.file, text);
        bool titled = false;
        for (size_t at = 0; at < text.size();) {
            const size_t next = std::min(text.find('\n', at), text.size());
            const std::string line = mkcontract::trim(text.substr(at, next - at));
            at = next + 1;
            if (line.rfind("## ", 0) == 0) section = mkcontract::trim(line.substr(3));
            else if (line.rfind("# ", 0) == 0) {
                if (!titled) list.title = mkcontract::trim(line.substr(2));
                titled = true;
            } else if (line.rfind("- ", 0) == 0) list.items.push_back({section, mkcontract::trim(line.substr(2))});
        }
        out.push_back(std::move(list));
    }
    std::sort(out.begin(), out.end(), [](const Checklist& a, const Checklist& b) { return a.name < b.name; });
    return out;
}

namespace {

std::string recordFile(const Checklist& list) { return list.file.substr(0, list.file.size() - 4) + ".results"; }

} // namespace

std::vector<CheckRecord> readCheckRecords(const Checklist& list) {
    std::vector<CheckRecord> out;
    std::string text;
    mkcontract::readFile(recordFile(list), text);
    for (size_t at = 0; at < text.size();) {
        const size_t next = std::min(text.find('\n', at), text.size());
        std::string line = text.substr(at, next - at);
        at = next + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        CheckRecord r;
        std::string* fields[] = {&r.date, &r.build, &r.who, &r.result, &r.item, &r.note};
        size_t field = 0;
        for (const char c : line) {
            if (c == '\t' && field + 1 < std::size(fields)) ++field;
            else *fields[field] += c;
        }
        if (field >= 4) out.push_back(std::move(r)); // else a comment, the format line or a conflict marker
    }
    // Lines of two branches come together in any order
    std::stable_sort(out.begin(), out.end(), [](const CheckRecord& a, const CheckRecord& b) { return a.date < b.date; });
    return out;
}

bool addCheckRecord(const Checklist& list, CheckRecord r, std::string& error) {
    if (r.date.empty()) r.date = nowText();
    const std::string path = recordFile(list);
    const bool made = mkcontract::pathExists(path) || mkcontract::writeFile(path, "# Answers to " + list.name + ".txt (MkQA): date, build, who, result, item, note\n@format qa-checks 1\n");
    std::string line;
    for (std::string* s : {&r.date, &r.build, &r.who, &r.result, &r.item, &r.note}) {
        for (char& c : *s)
            if (c == '\t' || c == '\n' || c == '\r') c = ' ';
        line += (line.empty() ? "" : "\t") + *s;
    }
    std::ofstream out(mkcontract::pathOf(path), std::ios::binary | std::ios::app);
    out << line << "\n";
    out.flush();
    if (made && out) return true;
    error = "cannot write " + path;
    return false;
}

const CheckRecord* lastRecord(const std::vector<CheckRecord>& records, const std::string& item, const std::string& build) {
    const auto it = std::find_if(records.rbegin(), records.rend(), [&](const CheckRecord& r) { return r.item == item && (build.empty() || r.build == build); });
    return it == records.rend() ? nullptr : &*it;
}

bool writeNewChecklist(const Project& project, const std::string& name, std::string& path, std::string& error) {
    path = mkcontract::utf8Of(mkcontract::pathOf(qaFolder(project)) / "checklists" / mkcontract::pathOf(fileSafe(name) + ".txt"));
    if (mkcontract::pathExists(path)) error = "it exists already";
    else if (!mkcontract::writeFile(path, "# " + name + "\n\n## Start\n- The game starts and shows its first screen\n- A match can be played to its end\n")) error = "cannot write " + path;
    return error.empty();
}

} // namespace mkqa
