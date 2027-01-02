#pragma once

#include <string>
#include <string_view>

namespace mkqa {

// A reason of the library (why a test can't run, what went wrong) in the window's language, line by line. A line that is none of
// its reasons (what the game or the system printed) stays as it is
std::string said(std::string_view english);

} // namespace mkqa
