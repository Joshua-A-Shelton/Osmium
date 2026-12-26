#pragma once

// The user's settings (spec §10.2), and reading them from a file.

#include "core/Json.h"
#include "editor/PluginDescription.h"

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace osmium::editor {

struct Settings
{
    std::string theme = "system"; // a theme's name, or this: one of the two below
    std::string lightTheme = "desktop"; // the desktop's own colors (DesktopTheme.h),
    std::string darkTheme = "desktop";  // or if it has none, "light" and "dark"
    std::string font = "JetBrains Mono";   // of files' text, by its name
    std::string interfaceFont = "system"; // of all the rest; or this: the desktop's own
    double fontSize = 14;    // logical pixels
    double lineHeight = 1.4; // a multiple of the font size
    size_t tabWidth = 4;
    bool insertSpaces = true; // to indent files whose lines don't say; else tabs
    bool closePairs = true;   // adds the closing bracket or quote
    bool minimap = true;      // beside files' text
    bool languageServers = true; // whether any are started
    bool renameInComments = false; // and strings; how each rename starts
    std::string buildFolder; // with compile_commands.json, in the project; empty for the latest
    bool caretBlink = true;
    bool ownTitleBar = true; // drawn by Osmium, not by the system
    double cornerRadius = 6; // of a window with that, in logical pixels; 0 for square corners
    bool reopenLast = false; // without arguments, start with the folder that was open last
    bool operator==(const Settings&) const = default;
};

// Applies a settings file on top of `settings`, leaving what it doesn't
// mention as it is: so the user's comes first, then the project's, if any. A
// project's may only have settings about editing. Entries with a mistake are skipped, and each gives a
// message that starts with its line. An unknown name with a "." is left to
// readPluginSettings().
//
//   { "editor.fontSize": 15, "theme": "light" }
enum class SettingsOf
{
    User,
    Project,
};
std::vector<std::string> readSettings(const Json& file, Settings& settings, SettingsOf whose = SettingsOf::User);

// Whether it's one of Osmium's, or begins like one, up to the ".".
bool isOwnSetting(std::string_view name);
bool beginsLikeOwnSetting(std::string_view name);

// The settings of the plugins that there are.
struct PluginSettings
{
    std::string plugin;
    std::vector<PluginSetting> settings;
    bool operator==(const PluginSettings&) const = default;
};
// The same for those: `values` has each one's name and value, and gets the
// file's. A name that belongs to none of these plugins is only logged.
std::vector<std::string> readPluginSettings(const Json& file, std::span<const PluginSettings> plugins,
                                            Json::Object& values, SettingsOf whose);

// What a new settings file starts out as: every setting explained, with its
// default, but none changed. A project's has only those it may set.
std::string newSettingsFile(SettingsOf whose = SettingsOf::User);

} // namespace osmium::editor
