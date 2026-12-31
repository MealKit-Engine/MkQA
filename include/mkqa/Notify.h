#pragma once

// Says that a run failed to a chat channel, through an incoming webhook (Slack, Discord, Teams and others that take a JSON message), with
// the curl that Windows, macOS and Linux have. The address is a secret: it comes from the command line or the MKQA_NOTIFY environment
// variable, never from a file of the project. No window/ImGui.
#include <string>

namespace mkqa {

std::string notifyBody(const std::string& url, const std::string& text); // {"text": ...}, for Discord {"content": ...}
bool isWebAddress(const std::string& url);                              // https:// or http:// and nothing curl would read as more than that
bool sendNotice(const std::string& url, const std::string& text, const std::string& folder, std::string& error); // folder: for the body's file

} // namespace mkqa
