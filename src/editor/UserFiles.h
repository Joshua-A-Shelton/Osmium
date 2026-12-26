#pragma once

// The user's own files, in the configuration folder (spec §10.2): their
// settings, themes and shortcuts, and what they add up to now.
//
//   settings.json   Settings.h
//   keys.json       ui/Keymap.h
//   themes/*.json   Theme.h
//   languages/*.json  Languages.h
//
// A project's own settings go on top: .osmium/settings.json in its folder.
//
// None of them has to exist. The load functions return a message for each
// mistake, starting with the file's name. A file that can't be read at all
// (it isn't valid JSON) changes nothing, so a slip while editing one
// doesn't throw everything back to the defaults.
//
// They're small, and read on the main thread.

#include "core/Error.h"
#include "core/Json.h"
#include "editor/Languages.h"
#include "editor/PluginDescription.h"
#include "editor/Settings.h"
#include "editor/Theme.h"
#include "ui/Keymap.h"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace osmium::editor {

// A file's contents as JSON, in whatever encoding it is. Nothing if it can't
// be read; that's added to the problems.
std::optional<Json> readUserFile(const std::filesystem::path& path, std::vector<std::string>& problems);
// Makes a file with these contents, and its folder, unless it's there already.
Result<std::filesystem::path> makeUserFile(std::filesystem::path path, const std::string& contents);

class UserFiles
{
public:
    // `folder` may be empty (the system doesn't give one): then there are
    // only the defaults. Nothing is read yet.
    explicit UserFiles(std::filesystem::path folder);

    const Settings& settings() const
    {
        return currentSettings;
    }
    // This stays the same object, so widgets can refer to it.
    const Theme& theme() const
    {
        return currentTheme;
    }
    const ui::Keymap& keymap() const
    {
        return currentKeymap;
    }

    Languages& languages()
    {
        return knownLanguages;
    }

    std::vector<std::string> loadKeys();
    // What plugins add. A key that's taken stays what it is: by one of
    // Osmium's commands, or an earlier one in the list. Loads the keys again.
    std::vector<std::string> setPluginCommands(std::vector<PluginCommand> commands);
    // Those that plugins didn't get, as another command has them.
    struct LostKeys
    {
        std::string command;
        std::vector<ui::KeyStroke> keys;
        std::string takenBy;  // a command
        bool hasOther = false; // the user gave it other keys
    };
    const std::vector<LostKeys>& lostKeys() const
    {
        return keysLost;
    }
    // The plugins there are now. Reads their settings again, from the files as
    // they were last loaded, and gives the mistakes that are new. Until it's
    // called, theirs aren't judged.
    std::vector<std::string> setPluginSettings(std::vector<PluginSettings> settings);
    // Of all of those, by name.
    const Json::Object& pluginValues() const
    {
        return currentPluginValues;
    }
    std::vector<std::string> loadLanguages()
    {
        return knownLanguages.load(languagesFolder());
    }
    std::vector<std::string> loadSettings(); // and the theme they name
    // The folder that's open, or empty. Loads the settings again.
    std::vector<std::string> setProject(const std::filesystem::path& folder);
    // Whether the desktop is dark, for the "system" theme. Loads the theme
    // that calls for.
    std::vector<std::string> setSystemDark(bool dark);
    // The same for the "desktop" theme: the desktop's own colors, or nothing
    // if it has none.
    std::vector<std::string> setDesktopTheme(std::optional<Theme> theme);
    // Whether the theme is the desktop's own.
    bool showsDesktopTheme() const
    {
        return desktopTheme && loadedTheme == "desktop";
    }

    // What a file that was just saved calls for loading again.
    enum class Kind
    {
        None,
        Keys,
        Settings, // or a theme
        Languages,
    };
    Kind kindOf(const std::filesystem::path& path) const;

    // The files to open for editing. One that doesn't exist yet is made,
    // explaining itself. For a built-in theme, which has no file, it's a
    // new theme based on it.
    Result<std::filesystem::path> keysFile() const;
    Result<std::filesystem::path> settingsFile() const;
    Result<std::filesystem::path> themeFile() const;
    // The language of a file with this name.
    Result<std::filesystem::path> languageFile(const std::filesystem::path& file) const;
    Result<std::filesystem::path> projectSettingsFile() const; // a folder must be open

private:
    std::filesystem::path themePath(std::string_view name) const;
    std::string themeName() const; // the one the settings call for
    // One that has no file: a built-in one, or the desktop's.
    std::optional<Theme> knownTheme(std::string_view name) const;
    std::vector<std::string> loadTheme();
    ui::Keymap builtInKeys() const; // and the plugins'
    void findLostKeys();
    std::vector<std::string> applyPluginSettings();
    std::filesystem::path projectSettingsPath() const;
    std::filesystem::path languagesFolder() const;
    Result<std::filesystem::path> makeOwn(std::filesystem::path path, const std::string& contents) const;

    std::filesystem::path folder;
    std::filesystem::path project;
    Settings userSettings;    // without the project's
    std::optional<Json> settingsFileRead; // as last read
    std::optional<Json> projectSettings; // as last read
    Settings currentSettings; // both
    Theme currentTheme;
    std::string loadedTheme; // currentTheme's name
    ui::Keymap currentKeymap;
    std::vector<PluginCommand> pluginCommands;
    std::vector<LostKeys> keysLost;
    std::optional<std::vector<PluginSettings>> pluginSettings;
    Json::Object currentPluginValues;
    std::vector<std::string> toldOfPlugins; // mistakes in their settings
    Languages knownLanguages;
    bool systemDark = true;
    std::optional<Theme> desktopTheme;
};

} // namespace osmium::editor
