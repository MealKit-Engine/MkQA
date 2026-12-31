#pragma once

// Picture tests: a project's own shots against the ones somebody approved. No window/ImGui.
//   <project>/tests/golden/shots.txt     the shots, one per line
//     <name> <scene> x y z yaw pitch [pbr|toon|unlit]    a scene from a fixed camera, drawn by MkRender (--render-golden): the project's look
//     game <name> tick <N|2.5s> [scene <file>] [seed <N>] [inputs <file.rec>] [size 1280x720]    the game itself at a tick, the bot or a recording plays
//     game <name> frame <N> [press <frame:widget,...>] [size 1280x720]                           its menus after N frames
//     tolerance [<name>] <difference 0-255> <percent>    how far a pixel may be off, and how many may be (usual: 8 0.5)
//     ignore <name> <x> <y> <width> <height>             a part that is never the same: a clock, a version
//   <project>/tests/golden/<name>.png    the approved picture; <name>@<windows|linux|macos>.png instead, where one system draws it differently
// The first kind of line is the engine's own format (engine/tests/golden), and MkRender skips the others.
#include "mkqa/Reports.h"

#include <cstdint>
#include <string>
#include <vector>

namespace mkqa {

struct Picture {
    int width = 0, height = 0;
    std::vector<uint8_t> rgba;
};
bool loadPicture(const std::string& path, Picture& out, std::string& error); // PNG
bool savePicture(const std::string& path, const Picture& picture, std::string& error);

struct PictureArea {
    int x = 0, y = 0, width = 0, height = 0;
};
struct PictureTolerance {
    int difference = 8;   // of one color channel, up to 255
    double percent = 0.5; // of the pixels
};
struct PictureDiff {
    bool same = false;
    std::string problem; // "1.2% of the picture is different (at most 0.5%), around 640, 80"
    double percent = 0.0;
    int largest = 0;
    PictureArea where; // around all that is different
    Picture marked;    // the approved one, dark, with what is different in red. Empty when nothing is, or the sizes differ
};
PictureDiff comparePictures(const Picture& approved, const Picture& shot, const PictureTolerance& tolerance, const std::vector<PictureArea>& ignored);

struct Shot {
    std::string name;
    bool game = false;
    std::string line; // of a scene shot, as MkRender reads it
    std::string when; // of a game shot: "300", "2.5s"; "" with frame
    uint32_t frame = 0;
    std::string scene, inputs, press;
    uint64_t seed = 1;
    uint32_t width = 1280, height = 720;
    PictureTolerance tolerance;
    std::vector<PictureArea> ignored;
};
std::string shotsFile(const Project& project);
std::vector<Shot> readShots(const Project& project, std::vector<std::string>* problems = nullptr);
bool addShot(const Project& project, const std::string& line, std::string& error); // a line of shots.txt, with the file when there is none

std::string approvedPicture(const Project& project, const std::string& name); // the file that counts on this system, also when it isn't there yet
std::string shotPicture(const Project& project, const std::string& id);       // what the last run drew: <build root>/build/mkqa/pictures/<id>.png
std::string diffPicture(const Project& project, const std::string& id);       // and where that is different
// What the last run drew becomes the approved picture
bool approvePicture(const Project& project, const std::string& id, const std::string& name, std::string& error);

// MkRender: installed, in a toolPath folder, or built in MEALKIT_TOOLS or beside the engine. "" when there is none
// Another program of the suite: built beside the engine or in MEALKIT_TOOLS, else installed. "" when there is none
std::string suiteTool(const Project& project, const std::string& name, const std::string& backend = {});
std::string sceneRenderer(const Project& project, const std::string& backend = {}); // "vulkan": of its Vulkan build (Windows)

} // namespace mkqa
