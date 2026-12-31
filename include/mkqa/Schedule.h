#pragma once

// Test runs every day without anybody there: the command goes into a script, which the system's own scheduler starts (the Task
// Scheduler on Windows, cron elsewhere). MkQA doesn't have to be open. No window/ImGui.
#include <string>
#include <vector>

namespace mkqa {

std::string scheduleName(const std::string& project); // "MkQA <folder> <8 hex of the path>": one per project
bool scheduleTime(const std::string& text, unsigned& hour, unsigned& minute); // "03:00"
// The script that runs command: .cmd on Windows, sh elsewhere
std::string scheduleScript(const std::vector<std::string>& command, bool windows);
// The crontab with the line of that name replaced, or added; with an empty line, removed
std::string crontabWith(const std::string& crontab, const std::string& name, const std::string& line);
std::string cronLine(const std::string& name, unsigned hour, unsigned minute, const std::string& script);

} // namespace mkqa
