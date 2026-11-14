#pragma once

#include <X11/Xlib.h>
#include <string>

// Session-local X11 coordination, not authentication or an arbitrary-command
// interface. The hotkey daemon remains the only authority for bindings/actions.
namespace screenshot_shortcuts {
constexpr const char* registry = "_NIGOR_SCREENSHOT_SHORTCUTS";
constexpr const char* request = "_NIGOR_SCREENSHOT_REQUEST";
constexpr const char* complete = "_NIGOR_SCREENSHOT_COMPLETE";
constexpr long version = 1;
constexpr unsigned long maxBindings = 256;
constexpr unsigned int modifierMask =
    ShiftMask | ControlMask | Mod1Mask | Mod4Mask | Mod5Mask;
enum Mode { NotScreenshot = 0, Full = 1, Region = 2 };
enum Result { Finished = 0, Failed = 1, NotBound = 2, Busy = 3 };

inline Mode modeForAction(const std::string& action) {
    if (action == "screenshot" || action == "screenshot_full") return Full;
    if (action == "screenshot_region") return Region;
    // Recognize the existing direct command too, including spacing. Do not
    // infer screenshot semantics from arbitrary shell wrappers or substrings.
    const std::string command = "/nigor/bin/nigor-screenshot";
    if (action.compare(0, command.size(), command) != 0) return NotScreenshot;
    size_t begin = action.find_first_not_of(" \t", command.size());
    if (begin == command.size() || begin == std::string::npos) return NotScreenshot;
    size_t end = action.find_last_not_of(" \t\r\n");
    const std::string mode = action.substr(begin, end - begin + 1);
    if (mode == "full") return Full;
    if (mode == "region") return Region;
    return NotScreenshot;
}
}  // namespace screenshot_shortcuts
