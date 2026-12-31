#include "mkqa/Pictures.h"

#include "mkqa/Scenarios.h"
#include "mkqa/Tests.h"

#include <mkcontract/Files.h>
#include <mkcontract/Text.h>
#include <mkcontract/Tool.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string_view>
#include <system_error>

// Static: SDL and Inflate.cpp have their own copies
#if defined(_MSC_VER)
#pragma warning(push, 0)
#pragma warning(disable : 4505) // functions that aren't used
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wsign-compare"
#endif
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include "stb_image.h"
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include "stb_image_write.h"
#if defined(__GNUC__) && !defined(_MSC_VER)
#pragma GCC diagnostic pop
#endif

namespace fs = std::filesystem;

namespace mkqa {
namespace {

#if defined(_WIN32)
constexpr const char* kSystem = "windows";
constexpr const char* kExe = ".exe";
#elif defined(__APPLE__)
constexpr const char* kSystem = "macos";
constexpr const char* kExe = "";
#else
constexpr const char* kSystem = "linux";
constexpr const char* kExe = "";
#endif

std::string fileSafe(std::string s) {
    for (char& c : s)
        if (std::string("<>:\"/\\|?* []").find(c) != std::string::npos) c = '-';
    return s;
}

bool readNumber(const std::string& s, double& out) {
    char* end = nullptr;
    out = std::strtod(s.c_str(), &end);
    return !s.empty() && end == s.c_str() + s.size();
}
bool readWhole(const std::string& s, long& out) {
    char* end = nullptr;
    out = std::strtol(s.c_str(), &end, 10);
    return !s.empty() && end == s.c_str() + s.size() && out >= 0;
}

std::string pictures(const Project& project) { return mkcontract::joinPath(workFolder(project), "pictures"); }
std::string golden(const Project& project, const std::string& file) { return mkcontract::utf8Of(mkcontract::pathOf(project.directory) / "tests" / "golden" / mkcontract::pathOf(file)); }

std::string percentText(double v) {
    char s[32];
    std::snprintf(s, sizeof(s), v < 0.1 ? "%.3f%%" : "%.1f%%", v);
    return s;
}

} // namespace

bool loadPicture(const std::string& path, Picture& out, std::string& error) {
    out = {};
    std::string bytes;
    if (!mkcontract::readFile(path, bytes)) {
        error = "cannot open " + path;
        return false;
    }
    int channels = 0;
    unsigned char* px = stbi_load_from_memory(reinterpret_cast<const unsigned char*>(bytes.data()), static_cast<int>(bytes.size()), &out.width, &out.height, &channels, 4);
    if (!px) {
        error = "not a readable PNG: " + path;
        return false;
    }
    out.rgba.assign(px, px + static_cast<size_t>(out.width) * static_cast<size_t>(out.height) * 4);
    stbi_image_free(px);
    return true;
}

bool savePicture(const std::string& path, const Picture& p, std::string& error) {
    std::string bytes;
    const auto append = [](void* to, void* data, int size) { static_cast<std::string*>(to)->append(static_cast<const char*>(data), static_cast<size_t>(size)); };
    if (p.rgba.empty() || !stbi_write_png_to_func(append, &bytes, p.width, p.height, 4, p.rgba.data(), p.width * 4) || !mkcontract::writeFile(path, bytes)) {
        error = "cannot write " + path;
        return false;
    }
    return true;
}

PictureDiff comparePictures(const Picture& a, const Picture& b, const PictureTolerance& tolerance, const std::vector<PictureArea>& ignored) {
    PictureDiff out;
    if (a.width != b.width || a.height != b.height) {
        out.percent = 100.0;
        out.problem = "the picture is " + std::to_string(b.width) + "x" + std::to_string(b.height) + ", the approved one " + std::to_string(a.width) + "x" + std::to_string(a.height);
        return out;
    }
    std::vector<bool> skip(static_cast<size_t>(a.width) * static_cast<size_t>(a.height));
    size_t counted = skip.size(), bad = 0;
    for (const PictureArea& area : ignored)
        for (int y = std::max(0, area.y); y < std::min(a.height, area.y + area.height); ++y)
            for (int x = std::max(0, area.x); x < std::min(a.width, area.x + area.width); ++x) {
                const size_t i = static_cast<size_t>(y) * static_cast<size_t>(a.width) + static_cast<size_t>(x);
                counted -= !skip[i];
                skip[i] = true;
            }
    int left = a.width, top = a.height, right = -1, bottom = -1;
    Picture marked = a;
    for (size_t i = 0; i < skip.size(); ++i) {
        uint8_t* m = &marked.rgba[i * 4];
        int d = 0;
        for (size_t c = 0; c < 3; ++c) {
            d = std::max(d, std::abs(int(a.rgba[i * 4 + c]) - int(b.rgba[i * 4 + c])));
            m[c] = static_cast<uint8_t>(m[c] / 4);
        }
        m[3] = 255;
        if (skip[i]) {
            m[2] = static_cast<uint8_t>(std::min(255, m[2] + 60)); // bluish: not looked at
            continue;
        }
        out.largest = std::max(out.largest, d);
        if (d <= tolerance.difference) continue;
        ++bad;
        m[0] = 255, m[1] = m[2] = 40;
        const int x = static_cast<int>(i % static_cast<size_t>(a.width)), y = static_cast<int>(i / static_cast<size_t>(a.width));
        left = std::min(left, x), right = std::max(right, x), top = std::min(top, y), bottom = std::max(bottom, y);
    }
    out.percent = counted ? 100.0 * static_cast<double>(bad) / static_cast<double>(counted) : 0.0;
    out.same = out.percent <= tolerance.percent;
    if (!bad) return out;
    out.where = {left, top, right - left + 1, bottom - top + 1};
    out.marked = std::move(marked);
    if (!out.same)
        out.problem = percentText(out.percent) + " of the picture is different (at most " + percentText(tolerance.percent) + "), in " + std::to_string(out.where.width) + "x" + std::to_string(out.where.height) +
                      " pixels at " + std::to_string(left) + ", " + std::to_string(top);
    return out;
}

std::string shotsFile(const Project& project) { return golden(project, "shots.txt"); }

std::vector<Shot> readShots(const Project& project, std::vector<std::string>* problems) {
    std::vector<Shot> shots;
    std::string text;
    if (!project.valid || !mkcontract::readFile(shotsFile(project), text)) return shots;
    const auto bad = [&](const std::string& line, const std::string& why) {
        if (problems) problems->push_back("\"" + line + "\": " + why);
    };
    const auto number = [](const std::string& s) {
        double v = 0.0;
        return readNumber(s, v);
    };
    struct About {
        std::string line, name;
        PictureTolerance tolerance;
        PictureArea area;
        bool ignore = false;
    };
    std::vector<About> about;
    for (const std::string& line : mkcontract::splitLines(text)) {
        if (line.empty() || line[0] == '#' || line[0] == '@') continue;
        const std::vector<std::string> w = mkcontract::splitWords(line);
        Shot s;
        // The engine's line first, so a shot may be called "game"
        if ((w.size() == 7 || w.size() == 8) && std::all_of(w.begin() + 2, w.begin() + 7, number)) {
            s.name = w[0], s.scene = w[1], s.line = line;
        } else if (w[0] == "tolerance" && (w.size() == 3 || w.size() == 4)) {
            About a{line, w.size() == 4 ? w[1] : std::string(), {}, {}, false};
            double d = 0.0, percent = 0.0;
            if (!readNumber(w[w.size() - 2], d) || !readNumber(w.back(), percent) || d < 0.0 || percent < 0.0) bad(line, "it is tolerance [<shot>] <difference> <percent>");
            else a.tolerance = {static_cast<int>(std::min(d, 255.0)), percent}, about.push_back(std::move(a));
            continue;
        } else if (w[0] == "ignore" && w.size() == 6) {
            About a{line, w[1], {}, {}, true};
            long v[4] = {};
            bool ok = true;
            for (size_t i = 0; i < 4; ++i) ok = ok && readWhole(w[i + 2], v[i]) && v[i] <= 65535;
            if (!ok) bad(line, "it is ignore <shot> <x> <y> <width> <height>");
            else a.area = {static_cast<int>(v[0]), static_cast<int>(v[1]), static_cast<int>(v[2]), static_cast<int>(v[3])}, about.push_back(std::move(a));
            continue;
        } else if (w[0] == "game" && w.size() >= 4) {
            s.game = true;
            s.name = w[1];
            std::string wrong;
            for (size_t i = 2; i < w.size() && wrong.empty(); i += 2) {
                const std::string value = i + 1 < w.size() ? w[i + 1] : std::string();
                long n = 0;
                unsigned x = 0, y = 0;
                if (w[i] == "tick" && isTime(value)) s.when = value;
                else if (w[i] == "frame" && readWhole(value, n) && n > 0) s.frame = static_cast<uint32_t>(n);
                else if (w[i] == "scene" && !value.empty()) s.scene = value;
                else if (w[i] == "inputs" && !value.empty()) s.inputs = value;
                else if (w[i] == "press" && !value.empty()) s.press = value;
                else if (w[i] == "seed" && readWhole(value, n)) s.seed = std::strtoull(value.c_str(), nullptr, 10);
                else if (w[i] == "size" && std::sscanf(value.c_str(), "%ux%u", &x, &y) == 2 && x >= 64 && y >= 64 && x <= 16384 && y <= 16384) s.width = x, s.height = y;
                else wrong = "cannot read \"" + w[i] + (value.empty() ? "" : " " + value) + "\"";
            }
            if (wrong.empty() && s.when.empty() == (s.frame == 0)) wrong = "it needs a tick or a frame";
            if (!wrong.empty()) {
                bad(line, wrong);
                continue;
            }
        } else {
            bad(line, "it is <name> <scene> x y z yaw pitch, or game <name> tick <N>");
            continue;
        }
        if (s.name.find_first_of("<>:\"/\\|?*@") != std::string::npos) bad(line, "the name becomes a file's");
        else if (std::any_of(shots.begin(), shots.end(), [&](const Shot& other) { return other.name == s.name; })) bad(line, "there is one of that name");
        else shots.push_back(std::move(s));
    }
    for (const bool own : {false, true}) // a shot's own tolerance over the one for all
        for (const About& a : about) {
            if (a.name.empty() == own) continue;
            bool found = false;
            for (Shot& s : shots) {
                if (own && s.name != a.name) continue;
                found = true;
                if (a.ignore) s.ignored.push_back(a.area);
                else s.tolerance = a.tolerance;
            }
            if (own && !found) bad(a.line, "there is no shot " + a.name);
        }
    return shots;
}

bool addShot(const Project& project, const std::string& line, std::string& error) {
    std::string text;
    const std::string file = shotsFile(project);
    if (!mkcontract::readFile(file, text))
        text = "# Picture tests (MkQA, tests/golden/<name>.png are the approved ones)\n"
               "#   <name> <scene> x y z yaw pitch [pbr|toon|unlit]      a scene from a fixed camera, drawn by MkRender\n"
               "#   game <name> tick <N|2.5s> [scene <file>] [seed <N>] [inputs <file.rec>] [size 1280x720]      the game itself\n"
               "#   game <name> frame <N> [press <frame:widget,...>]      its menus\n"
               "#   tolerance [<name>] <difference 0-255> <percent>\n"
               "#   ignore <name> <x> <y> <width> <height>\n";
    if (!text.empty() && text.back() != '\n') text += '\n';
    if (mkcontract::writeFile(file, text + line + "\n")) return true;
    error = "cannot write " + file;
    return false;
}

std::string approvedPicture(const Project& project, const std::string& name) {
    const std::string own = golden(project, name + "@" + kSystem + ".png");
    return mkcontract::pathExists(own) ? own : golden(project, name + ".png");
}
std::string shotPicture(const Project& project, const std::string& id) { return mkcontract::joinPath(pictures(project), fileSafe(id) + ".png"); }
std::string diffPicture(const Project& project, const std::string& id) { return mkcontract::joinPath(pictures(project), fileSafe(id) + "-diff.png"); }

bool approvePicture(const Project& project, const std::string& id, const std::string& name, std::string& error) {
    const std::string from = shotPicture(project, id), to = approvedPicture(project, name);
    std::string bytes;
    if (!mkcontract::readFile(from, bytes)) {
        error = "run " + id + " first: there is no picture of it";
        return false;
    }
    if (!mkcontract::writeFile(to, bytes)) {
        error = "cannot write " + to;
        return false;
    }
    std::error_code ec;
    fs::remove(mkcontract::pathOf(diffPicture(project, id)), ec);
    return true;
}

std::string sceneRenderer(const Project& project, const std::string& backend) { return suiteTool(project, "MkRender", backend); }

std::string suiteTool(const Project& project, const std::string& name, const std::string& backend) {
    // A checkout that was built says more about the engine at hand than an installed one
    std::vector<fs::path> places;
#if defined(_WIN32)
    wchar_t wide[1024];
    size_t length = 0;
    if (_wgetenv_s(&length, wide, L"MEALKIT_TOOLS") == 0 && length > 1) places.push_back(fs::path(wide));
#else
    if (const char* folder = std::getenv("MEALKIT_TOOLS"); folder && *folder) places.push_back(mkcontract::pathOf(folder));
#endif
    for (const std::string& engine : {buildRoot(project), project.engine})
        if (!engine.empty()) places.push_back(mkcontract::pathOf(engine) / "tools"), places.push_back(mkcontract::pathOf(engine).parent_path());
    const std::string exe = name + kExe;
    std::string installed = name;
    for (char& c : installed) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    const std::string tree = backend.empty() ? std::string(kSystem) : kSystem + ("-" + backend);
    for (const fs::path& p : places)
        for (const fs::path& file : {p / name / "build" / tree / "bin" / exe, backend.empty() ? p / installed / exe : fs::path()}) {
            std::error_code ec;
            if (fs::is_regular_file(file, ec)) return mkcontract::utf8Of(file);
        }
    if (!backend.empty()) return {};
    for (const mkcontract::ToolManifest& tool : mkcontract::findTools(mkcontract::toolSearchRoots()))
        if (tool.name == name) return tool.exe;
    return {};
}

} // namespace mkqa

#if defined(_MSC_VER)
#pragma warning(pop)
#endif
