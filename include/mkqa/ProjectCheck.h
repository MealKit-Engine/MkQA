#pragma once

// Every file of a project checked with one command (MkQA --check, MealKit-Contract docs/FORMATS.md "Checking a project"): first what can be said
// about any known format (mkcontract/Formats.h), then what each installed tool finds in its own files (--check-files). No window/ImGui.
#include "mkqa/Reports.h"

#include <mkcontract/Write.h>

#include <functional>
#include <string>
#include <vector>

namespace mkqa {

// A program that checks the files of its formats, or why it can't
struct Checker {
    std::string name; // "MkFx"
    std::vector<std::string> args; // empty: `why` says what is missing
    std::string why;
};
// The tools of the formats a project has files of, MkEditor and MkQA itself included (its scenarios and recordings are checked in this process, so
// its args stay empty and `why` too). toolPaths: folders looked in first, as the editor's --tool-path
std::vector<Checker> checkersFor(const Project& project, const std::vector<mkcontract::CheckedFile>& files, const std::vector<std::string>& toolPaths);

struct ProjectCheck {
    std::vector<mkcontract::CheckedFile> files; // in name order
    std::vector<std::string> notes;             // what was not checked, and why
    std::vector<std::string> failures;          // a program that didn't come to its end
    int errors = 0, warnings = 0;               // of the files
    bool passed() const { return errors == 0 && failures.empty(); }
};
ProjectCheck checkProject(const Project& project, const std::vector<std::string>& toolPaths, const std::function<bool()>& stopRequested = {});
// As MkQA --check prints it: files with findings (all: every file), then notes, then "CHECKED ..."
std::string checkText(const ProjectCheck& check, bool all = false);

} // namespace mkqa
