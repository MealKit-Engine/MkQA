#pragma once

// Desync dumps: in a multiplayer match every peer writes the state of the tick at which the peers no longer agree (engine game/DesyncDump.h),
//   desync_<seed>_t<tick>_p<player>.txt    "@format desync 1", player/tick/seed/content/note lines, [hashes], [state], [bodies]
// in <project>/build/desync during development and in desync/ of the game's user folder. The dumps of one desync are one entry of the list:
// here they are put side by side. The same as the engine's tools/desync_diff.ps1, for any number of peers. No window/ImGui.
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace mkqa {

struct DesyncDump {
    std::string file;
    uint32_t player = 0, tick = 0;
    uint64_t seed = 0;
    std::string content; // hash of the game's data, as written
    std::string note;    // why the dump says less than usual
    std::vector<std::pair<uint32_t, std::string>> hashes; // oldest first
    // Values by name, in the order of the file. Those of the physics: "body 3 position", "character 1 velocity"
    std::vector<std::pair<std::string, std::string>> state, physics;
};
bool readDesyncDump(const std::string& path, DesyncDump& out, std::string& error);

struct DesyncValue {
    std::string path;
    std::vector<std::string> values; // one per dump, "" where it isn't there
};
struct DesyncDiff {
    std::vector<uint32_t> players; // of the dumps, in their order
    long long tick = -1;           // the first one whose hashes differ, -1 when the common ones are all the same
    size_t commonTicks = 0;
    std::vector<DesyncValue> state, physics; // only what differs
    std::vector<uint32_t> odd;               // the players in the minority, with three dumps or more
    std::vector<std::string> notes;          // dumps of different matches or data, and what the dumps say themselves
};
DesyncDiff compareDumps(const std::vector<DesyncDump>& dumps);
// The first thing that differs: "slots[1].falls", "body 3 position", "" when nothing does
std::string firstField(const DesyncDiff& diff);
std::string desyncText(const DesyncDiff& diff, size_t most = 0); // for the command line and an issue. most: values of each kind, 0 for all

} // namespace mkqa
