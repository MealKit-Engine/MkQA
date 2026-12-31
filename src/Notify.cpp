#include "mkqa/Notify.h"

#include <mkcontract/Files.h>

#include <mkkit/Jobs.h>

#include <cstdio>
#include <filesystem>
#include <system_error>

namespace mkqa {

std::string notifyBody(const std::string& url, const std::string& text) {
    const bool discord = url.find("discord.com/api/webhooks") != std::string::npos || url.find("discordapp.com/api/webhooks") != std::string::npos;
    // Discord refuses more than 2000 characters
    std::string said = text;
    if (discord && said.size() > 1900) {
        size_t cut = 1900;
        while (cut > 0 && (static_cast<unsigned char>(said[cut]) & 0xC0) == 0x80) --cut; // not inside a character
        said = said.substr(0, cut) + "...";
    }
    std::string out = std::string("{\"") + (discord ? "content" : "text") + "\": \"";
    for (const char c : said) {
        if (c == '"' || c == '\\') out += '\\', out += c;
        else if (c == '\n') out += "\\n";
        else if (static_cast<unsigned char>(c) < 32) {
            char hex[8];
            std::snprintf(hex, sizeof hex, "\\u%04x", static_cast<unsigned>(c));
            out += hex;
        } else out += c;
    }
    return out + "\"}";
}

bool isWebAddress(const std::string& url) {
    if (url.rfind("https://", 0) != 0 && url.rfind("http://", 0) != 0) return false;
    for (const char c : url)
        if (static_cast<unsigned char>(c) <= 32 || c == '"') return false;
    return true;
}

bool sendNotice(const std::string& url, const std::string& text, const std::string& folder, std::string& error) {
    if (!isWebAddress(url)) {
        error = "not a web address";
        return false;
    }
    std::error_code ec;
    std::filesystem::create_directories(mkcontract::pathOf(folder), ec);
    const std::string body = mkcontract::joinPath(folder, "notify.json");
    if (!mkcontract::writeFile(body, notifyBody(url, text))) {
        error = "cannot write " + body;
        return false;
    }
    mkkit::RunOptions options;
    options.stop = mkkit::StopMode::Kill;
    options.timeoutSeconds = 60;
    const mkkit::RunResult r = mkkit::runProgram({"curl", "--silent", "--show-error", "--fail", "--globoff", "-X", "POST", "-H",
                                                  "Content-Type: application/json", "--data-binary", "@" + body, url},
                                                 options);
    std::filesystem::remove(mkcontract::pathOf(body), ec);
    if (r.exitCode == 0) return true;
    // curl may name the address, which is a secret
    error = r.output;
    for (size_t at = error.find(url); at != std::string::npos; at = error.find(url)) error.replace(at, url.size(), "<address>");
    return false;
}

} // namespace mkqa
