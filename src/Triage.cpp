#include "mkqa/Triage.h"

#include <mkcontract/Files.h>
#include <mkcontract/Text.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <system_error>
#include <unordered_set>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <shellapi.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace mkqa {
namespace {

std::string environment(const char* name) {
#if defined(_WIN32)
    wchar_t value[512];
    const std::wstring wide(name, name + std::char_traits<char>::length(name));
    const DWORD n = GetEnvironmentVariableW(wide.c_str(), value, 512);
    return n > 0 && n < 512 ? mkcontract::utf8Of(fs::path(value)) : std::string();
#else
    const char* value = std::getenv(name);
    return value ? value : "";
#endif
}

std::string escaped(const std::string& s) {
    std::string out;
    for (const char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c != '\r') out += c;
    }
    return out;
}
std::string unescaped(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '\\' || i + 1 == s.size()) out += s[i];
        else out += s[++i] == 'n' ? '\n' : s[i];
    }
    return out;
}

fs::path beside(const Entry& entry, const char* suffix) { return mkcontract::pathOf(entry.path).parent_path() / mkcontract::pathOf(entry.name + suffix); }

// A name of its own in folder: "clip.mp4", "clip-2.mp4"
fs::path freeName(const fs::path& folder, const fs::path& name) {
    fs::path out = folder / name;
    std::error_code ec;
    for (int n = 2; fs::exists(out, ec); ++n) {
        fs::path next = name.stem();
        next += "-" + std::to_string(n);
        next += name.extension();
        out = folder / next;
    }
    return out;
}

// A name that is safe as one folder's name on every system
std::string folderName(std::string s) {
    for (char& c : s)
        if (static_cast<unsigned char>(c) < 32 || std::string("<>:\"/\\|?*").find(c) != std::string::npos) c = '_';
    while (!s.empty() && (s.back() == '.' || s.back() == ' ')) s.pop_back();
    return s;
}

std::string percent(const std::string& s) {
    std::string out;
    for (const char c : s) {
        const unsigned char u = static_cast<unsigned char>(c);
        if ((u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || u == '-' || u == '_' || u == '.' || u == '~') out += c;
        else {
            char hex[4];
            std::snprintf(hex, sizeof(hex), "%%%02X", u);
            out += hex;
        }
    }
    return out;
}

// Not in the middle of a UTF-8 character
std::string cut(const std::string& s, size_t bytes) {
    if (s.size() <= bytes) return s;
    while (bytes > 0 && (static_cast<unsigned char>(s[bytes]) & 0xC0) == 0x80) --bytes;
    return s.substr(0, bytes);
}

bool isRepository(const std::string& s) {
    const size_t slash = s.find('/');
    return slash != std::string::npos && slash > 0 && slash + 1 < s.size() && s.find('/', slash + 1) == std::string::npos &&
           s.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_./") == std::string::npos;
}

// The origin remote in the .git/config of the project or of the repository it lies in
std::string originRemote(const fs::path& project) {
    std::error_code ec;
    for (fs::path p = fs::absolute(project, ec); !ec; p = p.parent_path()) {
        std::string text;
        if (mkcontract::readFile(mkcontract::utf8Of(p / ".git" / "config"), text)) {
            bool origin = false;
            for (const std::string& line : mkcontract::splitLines(text)) {
                if (line[0] == '[') origin = line == "[remote \"origin\"]";
                std::string key, value;
                if (origin && mkcontract::splitKeyValue(line, key, value) && key == "url") return value;
            }
            return {};
        }
        if (p == p.parent_path()) break;
    }
    return {};
}

} // namespace

std::string nowText() {
    const std::time_t t = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm local{};
#if defined(_WIN32)
    localtime_s(&local, &t);
#else
    localtime_r(&t, &local);
#endif
    char text[32];
    std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &local);
    return text;
}

const char* statusName(Status status) {
    switch (status) {
    case Status::New: return "new";
    case Status::Open: return "open";
    case Status::Fixed: return "fixed";
    case Status::Closed: return "closed";
    }
    return "?";
}

std::string triageFile(const Entry& entry) { return mkcontract::utf8Of(beside(entry, ".qa.txt")); }

Triage readTriage(const Entry& entry) {
    Triage t;
    std::string text;
    if (!mkcontract::readFile(triageFile(entry), text)) return t;
    for (const std::string& line : mkcontract::splitLines(text)) {
        std::string key, value;
        if (!mkcontract::splitKeyValue(line, key, value)) continue;
        if (key == "status") {
            for (const Status s : {Status::New, Status::Open, Status::Fixed, Status::Closed})
                if (value == statusName(s)) t.status = s;
        } else if (key == "owner") t.owner = value;
        else if (key == "fixedIn") t.fixedIn = value;
        else if (key == "issue") t.issue = value;
        else if (key == "note") t.note = unescaped(value);
        else if (key == "changed") t.changed = value;
        else t.others.push_back(line);
    }
    if (t.changed.empty()) t.changed = "?"; // written by hand
    return t;
}

bool changeTriage(const Entry& entry, const std::string& who, const std::function<void(Triage&)>& change, std::string& error) {
    Triage t = readTriage(entry);
    change(t);
    t.changed = nowText() + " " + who;
    std::string text = "# What was decided about " + entry.name + " (MkQA)\n@format qa-report 1\n";
    if (t.status != Status::New) text += std::string("status ") + statusName(t.status) + "\n";
    const auto line = [&](const char* key, const std::string& value) {
        const std::string v = mkcontract::trim(escaped(value));
        if (!v.empty()) text += std::string(key) + " " + v + "\n";
    };
    line("owner", t.owner);
    line("fixedIn", t.fixedIn);
    line("issue", t.issue);
    line("note", t.note);
    for (const std::string& other : t.others) text += other + "\n";
    line("changed", t.changed);
    if (mkcontract::writeFile(triageFile(entry), text)) return true;
    error = "cannot write " + triageFile(entry);
    return false;
}

int compareVersions(const std::string& a, const std::string& b) {
    size_t i = 0, k = 0;
    const auto number = [](const std::string& s, size_t& at) {
        while (at < s.size() && (s[at] < '0' || s[at] > '9')) ++at;
        unsigned long long v = 0;
        while (at < s.size() && s[at] >= '0' && s[at] <= '9') v = v * 10 + static_cast<unsigned long long>(s[at++] - '0');
        return v;
    };
    while (i < a.size() || k < b.size()) {
        const unsigned long long x = number(a, i), y = number(b, k);
        if (x != y) return x < y ? -1 : 1;
    }
    return 0;
}

GroupTriage groupTriage(const std::vector<Report>& reports, const std::vector<Triage>& triage, size_t index) {
    GroupTriage out{index, false};
    if (reports[index].crashKey.empty()) return out;
    const std::vector<size_t> same = sameCrash(reports, index); // newest first
    const auto decided = std::find_if(same.begin(), same.end(), [&](size_t i) { return triage[i].touched(); });
    if (decided == same.end()) return out;
    out.from = *decided;
    if (triage[*decided].status != Status::Fixed) return out;
    const std::string& fixedIn = triage[*decided].fixedIn;
    out.cameBack = std::any_of(same.begin(), decided, [&](size_t i) { return fixedIn.empty() || compareVersions(reports[i].value("gameVersion"), fixedIn) >= 0; });
    return out;
}

std::vector<std::string> attachedFiles(const Entry& entry) {
    std::vector<std::string> out;
    std::error_code ec;
    for (fs::directory_iterator it(beside(entry, ".files"), ec), end; !ec && it != end; it.increment(ec)) out.push_back(mkcontract::utf8Of(it->path()));
    std::sort(out.begin(), out.end());
    return out;
}

bool attachFile(const Entry& entry, const std::string& file, std::string& error) {
    const fs::path from = mkcontract::pathOf(file), folder = beside(entry, ".files");
    std::error_code ec;
    if (!fs::is_regular_file(from, ec)) {
        error = "no such file";
        return false;
    }
    fs::create_directories(folder, ec);
    if (!ec) fs::copy_file(from, freeName(folder, from.filename()), ec);
    if (ec) error = ec.message();
    return !ec;
}

bool moveToTrash(const std::string& path, std::string& error) {
    std::error_code ec;
    const fs::path from = fs::absolute(mkcontract::pathOf(path), ec).lexically_normal();
    if (ec || !fs::exists(fs::symlink_status(from, ec))) {
        error = "no such file";
        return false;
    }
#if defined(_WIN32)
    std::wstring list = fs::path(from).make_preferred().wstring();
    list += L'\0'; // two zeros end the list
    SHFILEOPSTRUCTW op{};
    op.wFunc = FO_DELETE;
    op.pFrom = list.c_str();
    // Asks before it deletes what doesn't fit into the recycle bin (a network folder has none)
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI | FOF_WANTNUKEWARNING;
    const int result = SHFileOperationW(&op);
    if (result == 0 && !op.fAnyOperationsAborted) return true;
    error = op.fAnyOperationsAborted ? "cancelled" : "the recycle bin refused it (" + std::to_string(result) + ")";
    return false;
#else
    const std::string home = environment("HOME");
#if defined(__APPLE__)
    const fs::path folder = fs::path(home) / ".Trash";
    if (home.empty()) {
        error = "no home folder";
        return false;
    }
    fs::rename(from, freeName(folder, from.filename()), ec);
    if (ec) error = ec.message(); // another disk has a trash of its own, which only Finder may use
    return !ec;
#else
    // The freedesktop.org trash: the home one, or .Trash-<user id> at the top of the disk the file is on
    const std::string data = environment("XDG_DATA_HOME");
    fs::path trash = data.empty() ? fs::path(home) / ".local" / "share" / "Trash" : fs::path(data) / "Trash";
    const auto device = [](const fs::path& p) {
        struct stat s{};
        return ::stat(p.c_str(), &s) == 0 ? s.st_dev : dev_t(0);
    };
    fs::path top; // of another disk
    fs::create_directories(trash, ec);
    if ((home.empty() && data.empty()) || device(trash) != device(from.parent_path())) {
        top = from.parent_path();
        while (top != top.parent_path() && device(top.parent_path()) == device(top)) top = top.parent_path();
        trash = top / (".Trash-" + std::to_string(::getuid()));
    }
    fs::create_directories(trash / "files", ec);
    if (!ec) fs::create_directories(trash / "info", ec);
    if (ec) {
        error = "cannot use the trash " + mkcontract::utf8Of(trash) + ": " + ec.message();
        return false;
    }
    const fs::path to = freeName(trash / "files", from.filename());
    fs::path info = trash / "info" / to.filename();
    info += ".trashinfo";
    std::string original = percent(mkcontract::utf8Of(top.empty() ? from : from.lexically_relative(top)));
    for (size_t at; (at = original.find("%2F")) != std::string::npos;) original.replace(at, 3, "/");
    std::string when = nowText() + ":00";
    when[10] = 'T';
    if (!mkcontract::writeFile(mkcontract::utf8Of(info), "[Trash Info]\nPath=" + original + "\nDeletionDate=" + when + "\n")) {
        error = "cannot write to the trash " + mkcontract::utf8Of(trash);
        return false;
    }
    fs::rename(from, to, ec);
    if (!ec) return true;
    error = ec.message();
    fs::remove(info, ec);
    return false;
#endif
#endif
}

bool trashReport(const Entry& entry, std::string& error) {
    for (const std::string& file : entry.parts.empty() ? std::vector<std::string>{entry.path} : entry.parts)
        if (!moveToTrash(file, error)) return false;
    std::error_code ec;
    for (const char* suffix : {".qa.txt", ".files"})
        if (const fs::path p = beside(entry, suffix); fs::exists(p, ec) && !moveToTrash(mkcontract::utf8Of(p), error)) return false;
    return true;
}

std::string qaFolder(const Project& project) { return mkcontract::joinPath(project.directory, "qa"); }

QaSettings readQaSettings(const Project& project) {
    QaSettings s;
    if (!project.valid) return s;
    const std::string file = mkcontract::joinPath(qaFolder(project), "settings.txt");
    const auto full = [&](const std::string& folder) { // relative ones count from the project
        if (folder.empty()) return folder;
        const fs::path p = mkcontract::pathOf(folder);
        return mkcontract::utf8Of((p.is_absolute() ? p : mkcontract::pathOf(project.directory) / p).lexically_normal());
    };
    s.sharedReports = full(mkcontract::readKey(file, "sharedReports"));
    s.results = full(mkcontract::readKey(file, "results"));
    for (const std::string& folder : mkcontract::readKeys(file, "symbols")) s.symbols.push_back(full(folder));
    s.jobs = static_cast<unsigned>(std::strtoul(mkcontract::readKey(file, "jobs").c_str(), nullptr, 10));
    s.retries = static_cast<unsigned>(std::strtoul(mkcontract::readKey(file, "retry").c_str(), nullptr, 10));
    for (const std::string& line : mkcontract::readKeys(file, "suite")) {
        std::vector<std::string> words = mkcontract::splitWords(line);
        if (words.empty()) continue;
        QaSettings::Suite suite{words[0], {}};
        suite.tags.assign(words.begin() + 1, words.end());
        s.suites.push_back(std::move(suite));
    }
    s.github = mkcontract::readKey(file, "github");
    if (s.github.find("github.com") != std::string::npos) s.github = githubRepository(s.github);
    if (s.github.empty()) s.github = githubRepository(originRemote(mkcontract::pathOf(project.directory)));
    if (!isRepository(s.github)) s.github.clear();
    return s;
}

bool setSharedReports(const Project& project, const std::string& folder) {
    const std::string file = mkcontract::joinPath(qaFolder(project), "settings.txt");
    if (!mkcontract::pathExists(file) && !mkcontract::writeFile(file, "# MkQA settings of this project (MkQA README \"Files of a project\")\n@format qa-settings 1\n")) return false;
    return mkcontract::writeKey(file, "sharedReports", folder);
}

std::string userName() {
#if defined(_WIN32)
    const std::string name = environment("USERNAME");
#else
    const std::string name = environment("USER");
#endif
    return name.empty() ? "someone" : name;
}

std::string userAtPc() {
#if defined(_WIN32)
    std::string pc = environment("COMPUTERNAME");
#else
    char host[256] = {};
    std::string pc = ::gethostname(host, sizeof(host) - 1) == 0 ? host : "";
    pc = pc.substr(0, pc.find('.'));
#endif
    return folderName(userName() + (pc.empty() ? "" : "@" + pc));
}

std::vector<Entry> listShared(const std::string& shared) {
    std::vector<Entry> out;
    if (shared.empty()) return out;
    std::error_code ec;
    const auto add = [&](const std::string& folder, const std::string& from) {
        for (Entry& e : listEntries(folder)) {
            e.from = from;
            out.push_back(std::move(e));
        }
    };
    add(shared, "?");
    for (fs::directory_iterator it(mkcontract::pathOf(shared), ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code failed;
        const std::string name = mkcontract::utf8Of(it->path().filename());
        if (it->is_directory(failed)) {
            if (name != "bugreports" && name != "crash" && name != "replays" && name != "desync") add(mkcontract::utf8Of(it->path()), name);
            continue;
        }
        const fs::path extension = it->path().extension();
        if (extension != ".zip" && extension != ".rec") continue;
        Entry e; // a loose one: what kind of report a zip is shows when it is read (loadReport)
        e.kind = extension == ".rec" ? Kind::Replay : Kind::Bug;
        e.path = mkcontract::utf8Of(it->path());
        e.name = mkcontract::utf8Of(it->path().stem());
        e.stamp = stampOf(e.name);
        e.bytes = static_cast<uint64_t>(it->file_size(failed));
        e.from = "?";
        out.push_back(std::move(e));
    }
    return out;
}

std::vector<Entry> mergeEntries(std::vector<Entry> own, std::vector<Entry> shared, const std::string& me) {
    std::unordered_set<std::string> mine;
    for (const Entry& e : shared)
        if (e.from == me) mine.insert(std::string(kindName(e.kind)) + "/" + e.name + "/" + std::to_string(e.bytes));
    std::erase_if(own, [&](const Entry& e) { return mine.count(std::string(kindName(e.kind)) + "/" + e.name + "/" + std::to_string(e.bytes)) > 0; });
    own.insert(own.begin(), std::make_move_iterator(shared.begin()), std::make_move_iterator(shared.end())); // first: what is decided about a desync lies there
    joinDesyncs(own);
    sortEntries(own);
    return own;
}

bool shareReport(const Entry& entry, const std::string& shared, const std::string& me, std::string& error) {
    if (shared.empty()) {
        error = "no shared folder";
        return false;
    }
    std::error_code ec;
    if (!fs::is_directory(mkcontract::pathOf(shared), ec)) {
        error = "cannot reach " + shared;
        return false;
    }
    const char* kind = entry.kind == Kind::Bug ? "bugreports" : entry.kind == Kind::Crash ? "crash" : entry.kind == Kind::Desync ? "desync" : "replays";
    const fs::path folder = mkcontract::pathOf(shared) / mkcontract::pathOf(me) / kind;
    fs::create_directories(folder, ec);
    // The report last and under another name until it is whole: others list the folder meanwhile
    for (const char* suffix : {".qa.txt", ".files"}) {
        const fs::path from = beside(entry, suffix);
        std::error_code none;
        if (!ec && fs::exists(from, none)) fs::copy(from, folder / from.filename(), fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
    }
    for (const std::string& file : entry.parts.empty() ? std::vector<std::string>{entry.path} : entry.parts) {
        const fs::path from = mkcontract::pathOf(file), to = folder / from.filename();
        fs::path part = to;
        part += ".part";
        if (!ec) fs::copy_file(from, part, fs::copy_options::overwrite_existing, ec);
        if (!ec) fs::rename(part, to, ec);
    }
    if (ec) error = ec.message();
    return !ec;
}

std::string githubRepository(const std::string& remote) {
    size_t at = remote.find("github.com");
    if (at == std::string::npos) return {};
    std::string name = remote.substr(at + 10);
    if (name.empty() || (name[0] != '/' && name[0] != ':')) return {};
    name.erase(0, 1);
    while (!name.empty() && name.back() == '/') name.pop_back();
    if (name.size() > 4 && name.compare(name.size() - 4, 4, ".git") == 0) name.resize(name.size() - 4);
    return isRepository(name) ? name : std::string();
}

std::string issueTitle(const Report& r) {
    const std::string note = mkcontract::trim(r.value("note"));
    std::string title = r.entry.kind == Kind::Crash ? "Crash: " + (r.crashSite.empty() ? std::string("unknown place") : r.crashSite) : r.entry.kind == Kind::Desync ? "Desync: " + r.desyncSite : note;
    if (title.empty()) title = std::string(r.entry.kind == Kind::Replay ? "Replay" : "Bug report") + " of " + (r.entry.stamp.empty() ? r.entry.name : r.entry.stamp);
    return cut(title, 200);
}

std::string issueBody(const Report& r) {
    std::string s;
    if (!r.value("note").empty()) s += r.value("note") + "\n\n";
    if (!r.crashSite.empty()) s += "**" + r.crashSite + "**\n\n";
    s += "| | |\n|---|---|\n| report | " + std::string(kindName(r.entry.kind)) + " " + r.entry.name + " |\n";
    for (const auto& [k, v] : r.info) {
        if (k == "note" || v.empty()) continue;
        std::string value = v;
        for (size_t at = 0; (at = value.find('|', at)) != std::string::npos; at += 2) value.replace(at, 1, "\\|");
        s += "| " + k + " | " + value + " |\n";
    }
    if (r.recording.valid) s += "| recording | " + std::to_string(r.recording.players) + " player(s), " + std::to_string(r.recording.ticks) + " ticks |\n";
    if (!r.dumps.empty()) s += "\n```\n" + desyncText(r.desync, 20) + "```\n";
    if (!r.stack.frames.empty()) {
        CrashStack stack = r.stack; // the places' files without the folders of the PC that built the game
        for (StackFrame& f : stack.frames)
            for (CodePlace& p : f.places) p.file.erase(0, p.file.find_last_of("/\\") + 1);
        s += "\nCall stack:\n```\n" + stackText(stack) + "```\n";
    } else if (!r.crash.empty()) {
        s += "\n```\n" + r.crash + (r.crash.back() == '\n' ? "" : "\n") + "```\n";
    }
    return s;
}

std::string newIssueUrl(const std::string& repository, const std::string& title, const std::string& body) {
    const std::string start = "https://github.com/" + repository + "/issues/new?title=" + percent(title) + "&body=";
    constexpr size_t kMostUrl = 7500; // github.com answers longer ones with an error
    std::string text = percent(body);
    for (size_t keep = body.size(); start.size() + text.size() > kMostUrl && keep > 0;) {
        keep = keep * 9 / 10;
        text = percent(cut(body, keep) + "\n...");
    }
    return start + text;
}

std::string issueUrl(const std::string& repository, const std::string& issue) {
    const std::string s = mkcontract::trim(issue);
    if (s.rfind("https://", 0) == 0 || s.rfind("http://", 0) == 0) return s;
    const std::string number = s.substr(!s.empty() && s[0] == '#' ? 1 : 0);
    if (number.empty() || number.find_first_not_of("0123456789") != std::string::npos || repository.empty()) return {};
    return "https://github.com/" + repository + "/issues/" + number;
}

} // namespace mkqa
