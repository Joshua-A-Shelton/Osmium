#pragma once

// The user's settings (spec §10.2), and reading them from a file.

#include "core/Json.h"

#include <cstddef>
#include <string>
#include <vector>

namespace osmium::editor {

struct Settings
{
    std::string theme = "system"; // a theme's name, or this: one of the two below
    std::string lightTheme = "desktop"; // the desktop's own colors (DesktopTheme.h),
    std::string darkTheme = "desktop";  // or if it has none, "light" and "dark"
    double fontSize = 14;    // logical pixels
    double lineHeight = 1.4; // a multiple of the font size
    size_t tabWidth = 4;
    bool caretBlink = true;
    bool ownTitleBar = true; // drawn by Osmium, not by the system
    double cornerRadius = 6; // of a window with that, in logical pixels; 0 for square corners
    bool operator==(const Settings&) const = default;
};

// Applies a settings file on top of `settings`, leaving what it doesn't
// mention as it is: so layers (the user's, later a workspace's) are applied
// one after another. Entries with a mistake are skipped, and each gives a
// message that starts with its line.
//
//   { "editor.fontSize": 15, "theme": "light" }
std::vector<std::string> readSettings(const Json& file, Settings& settings);

// What a new settings file starts out as: every setting explained, with its
// default, but none changed.
std::string newSettingsFile();

} // namespace osmium::editor
