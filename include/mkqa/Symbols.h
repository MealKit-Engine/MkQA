#pragma once

// From the offsets of a crash report's call stack to functions and lines. No window/ImGui (tests/QaTests.cpp).
// The engine writes "module = ", "build = " and "stack:" lines into crash.txt (engine platform/System.h installCrashHandler); the tools'
// own reports (MkKit Crash.h) have a stack too, in the form of backtrace_symbols and without a build. The symbols of a build:
//   <build root>/build/symbols/<build id>/   kept by every Export (engine cmake/MealKitExport.cmake)
//   <folder>/<build id>/                      the same on another PC or a share ("symbols <folder>" in the project's qa/settings.txt)
//   <build root>/build/<os>/<config>/bin/     what is built now, when it is that build
// The names come from programs that are already there: dbghelp.dll on Windows, atos on macOS, addr2line or llvm-symbolizer elsewhere
#include <cstdint>
#include <string>
#include <vector>

namespace mkqa {

struct CodePlace {
    std::string function; // without parameters: "mealkit::World::step"
    std::string file;
    uint32_t line = 0; // 0: not known
};
struct StackFrame {
    std::string module; // file name, "?" when the address is in none
    uint64_t offset = 0; // from the start of the module
    bool own = false;    // in the game itself, not in a system library
    // The function, outermost last: the ones before it were inlined into it. Empty: not known
    std::vector<CodePlace> places;
};

struct CrashStack {
    std::string module, build; // of the game: its file name and build id
    std::vector<StackFrame> frames; // innermost first
};
CrashStack parseStack(const std::string& crashText);

// "mealkit::World::step", the same for every compiler: no parameters, no clone suffix
std::string plainFunction(std::string name);

// The id the linker gave a program (PDB GUID and age, GNU build id, LC_UUID) as crash.txt writes it, "" when it has none
std::string fileBuildId(const std::string& path);

// Where to look for symbols
struct SymbolSource {
    std::string buildRoot;            // mkqa::buildRoot, "" without a project
    std::vector<std::string> folders; // more folders like build/symbols
    std::string cache;                // resolved names are kept here, so they outlive the build; "" for no cache
};
SymbolSource symbolSource(const std::string& buildRoot, std::vector<std::string> folders); // with the cache in the user's MealKit folder

// The file that has the symbols of that build ("" if none): <module>.debug, <module>.dSYM, or the program with its .pdb beside it
std::string findSymbols(const SymbolSource& source, const std::string& module, const std::string& build);

// Fills in the places of the game's own frames. false: problem says what is missing (shown in the detail)
bool resolveStack(const SymbolSource& source, CrashStack& stack, std::string& problem);

// "World::step (World.cpp:120)", or "Game.exe+0x1a2b"
std::string frameText(const StackFrame& frame);
// The whole stack, one frame per line, for the detail page and an issue
std::string stackText(const CrashStack& stack);

// The innermost frame of the game's own code, without the abort that follows a failed check. nullptr when there is none
const StackFrame* crashFrame(const CrashStack& stack);

// What stays the same when the same crash comes again: the innermost frames of the game. With functions it holds across builds and
// systems, with offsets only within one build. "" when the stack has no frame of the game
std::string stackKey(const CrashStack& stack);

// The output of addr2line/llvm-symbolizer (-a -f -i -C): per address its places, innermost first
std::vector<std::vector<CodePlace>> parseAddr2line(const std::string& output, size_t count);
// The same of atos -i (macOS)
std::vector<std::vector<CodePlace>> parseAtos(const std::string& output, size_t count);

} // namespace mkqa
