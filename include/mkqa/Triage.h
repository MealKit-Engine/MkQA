#pragma once

// What people decide about a report: its status, who has it, a note, the version that fixes it, an issue, attached files. It lies beside
// the report as <name>.qa.txt (attached files in <name>.files/), so in a shared folder everybody sees the same. No window/ImGui.
//   status open | fixed | closed      no line: new
//   owner <name>     fixedIn <version>     issue <address or number>     note <text>     changed <date> <name>
// The project's own settings are in <project>/qa/settings.txt, which belongs into version control:
//   sharedReports <folder>   reports of several PCs: <folder>/<name>@<PC>/{bugreports,crash,replays}/..., and loose files in the folder
//   symbols <folder>         more symbols (Symbols.h), may repeat
//   results <folder>         where the results of test runs are kept (History.h)
//   github <owner>/<repo>    where issues go (default: the origin remote of the project)
//   suite <name> <tag> ...   a suite of tests (Scenarios.h), may repeat
//   jobs <n>, retry <n>      how many tests run at once, and how often a failed one runs again (Runner.h)
#include "mkqa/Reports.h"

#include <functional>
#include <string>
#include <vector>

namespace mkqa {

enum class Status { New, Open, Fixed, Closed };
const char* statusName(Status status); // "new", "open", "fixed", "closed"

struct Triage {
    Status status = Status::New;
    std::string owner, fixedIn, issue, note;
    std::string changed; // "2026-12-27 18:20 dana", "" when nobody has touched the report
    std::vector<std::string> others; // lines of a newer MkQA: kept
    bool touched() const { return !changed.empty(); }
    bool done() const { return status == Status::Fixed || status == Status::Closed; }
};
std::string triageFile(const Entry& entry);
Triage readTriage(const Entry& entry);
// Reads the file again, changes it and writes it, so a change somebody made meanwhile to another field stays
bool changeTriage(const Entry& entry, const std::string& who, const std::function<void(Triage&)>& change, std::string& error);

// What a row of the list shows: for the reports of one crash together, what was last decided about any of them
struct GroupTriage {
    size_t from = 0;       // the report whose file says it
    bool cameBack = false; // it was fixed, and a newer report comes from a version that should have the fix
};
GroupTriage groupTriage(const std::vector<Report>& reports, const std::vector<Triage>& triage, size_t index);
// "0.9.10" is newer than "0.9.9"
int compareVersions(const std::string& a, const std::string& b);

std::vector<std::string> attachedFiles(const Entry& entry); // full paths, by name
bool attachFile(const Entry& entry, const std::string& file, std::string& error); // a copy: a picture, a video, a save

// Moves a file or folder to the system's trash
bool moveToTrash(const std::string& path, std::string& error);
// The report with what belongs to it
bool trashReport(const Entry& entry, std::string& error);

struct QaSettings {
    std::string sharedReports; // full path, "" for none
    std::vector<std::string> symbols;
    std::string results;
    std::string github; // "owner/repo", "" when neither the settings nor the remote name one
    struct Suite {
        std::string name;
        std::vector<std::string> tags;
    };
    std::vector<Suite> suites;
    unsigned jobs = 0; // 0: by the number of cores
    unsigned retries = 0;
};
std::string qaFolder(const Project& project); // <project>/qa
QaSettings readQaSettings(const Project& project);
bool setSharedReports(const Project& project, const std::string& folder);

// "dana", and "dana@PC-7": the name of this person and of their folder in the shared one
std::string userName();
std::string userAtPc();
std::string nowText(); // "2026-12-27 18:20"

// The reports in the shared folder. Entry::from says whose they are
std::vector<Entry> listShared(const std::string& sharedFolder);
// Both lists, newest first; a report of mine that I shared shows once, as the shared one
std::vector<Entry> mergeEntries(std::vector<Entry> own, std::vector<Entry> shared, const std::string& me);
// A copy for the others, with what was decided about it
bool shareReport(const Entry& entry, const std::string& sharedFolder, const std::string& me, std::string& error);

// "owner/repo" of a github.com remote address, "" for others
std::string githubRepository(const std::string& remote);
std::string issueTitle(const Report& report);
std::string issueBody(const Report& report); // Markdown, without paths of this PC
// github.com's form for a new issue, filled in. A long body is cut: addresses have a limit
std::string newIssueUrl(const std::string& repository, const std::string& title, const std::string& body);
// "#12", "12" or an address → the address to open, "" when it is neither
std::string issueUrl(const std::string& repository, const std::string& issue);

} // namespace mkqa
