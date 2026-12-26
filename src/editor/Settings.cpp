#include "editor/Settings.h"

#include "core/Log.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <iterator>
#include <string_view>

namespace osmium::editor {

namespace {

bool setText(const Json& value, std::string& setting)
{
    if (value.string())
    {
        setting = *value.string();
    }
    return value.string();
}

bool setNumber(const Json& value, double least, double most, double& setting)
{
    const double* number = value.number();
    if (!number || *number < least || *number > most)
    {
        return false;
    }
    setting = *number;
    return true;
}

struct Setting
{
    std::string_view name;
    std::string_view normal; // the default, as written in a file
    std::string_view description;
    std::string_view expected; // for messages: "must be ..."
    bool (*set)(const Json& value, Settings& settings); // false if the value won't do
    bool forProjects = false; // about editing: a project may have its own
};

constexpr Setting settingList[] = {
    {"theme", "\"system\"",
     "The theme: \"dark\", \"light\", the name of a file in the themes folder,\n"
     "or \"system\" to follow the desktop.",
     "the name of a theme", [](const Json& v, Settings& s) { return setText(v, s.theme); }},
    {"theme.light", "\"desktop\"",
     "Which theme \"system\" uses when the desktop is light, and when it's dark.\n"
     "\"desktop\" is made of the desktop's own colors and title bar buttons. Only\n"
     "KDE has those: elsewhere, it's \"light\" or \"dark\".",
     "the name of a theme", [](const Json& v, Settings& s) { return setText(v, s.lightTheme); }},
    {"theme.dark", "\"desktop\"", "", "the name of a theme",
     [](const Json& v, Settings& s) { return setText(v, s.darkTheme); }},
    {"editor.font", "\"JetBrains Mono\"",
     "The font of files' text: the name of an installed one. It has to be monospace.\n"
     "JetBrains Mono comes with Osmium.",
     "the name of a font", [](const Json& v, Settings& s) { return setText(v, s.font); }},
    {"editor.fontSize", "14", "The text's size, in pixels (before the display's scaling): 6 to 72.",
     "a number from 6 to 72", [](const Json& v, Settings& s) { return setNumber(v, 6, 72, s.fontSize); }},
    {"editor.lineHeight", "1.4", "The height of a line, as a multiple of the text's size: 1 to 3.",
     "a number from 1 to 3", [](const Json& v, Settings& s) { return setNumber(v, 1, 3, s.lineHeight); }},
    {"editor.tabWidth", "4",
     "How many columns a tab takes: 1 to 16. Also how many spaces the Tab key\n"
     "types, in a file that isn't indented yet.",
     "a whole number from 1 to 16",
     [](const Json& v, Settings& s) {
         double width = 0;
         if (!setNumber(v, 1, 16, width) || width != std::floor(width))
         {
             return false;
         }
         s.tabWidth = static_cast<size_t>(width);
         return true;
     },
     true},
    {"editor.insertSpaces", "true",
     "Whether to indent with spaces (or else tabs) in a file that isn't indented\n"
     "yet. Any other goes on as it is.",
     "true or false",
     [](const Json& v, Settings& s) {
         s.insertSpaces = v.boolean() ? *v.boolean() : s.insertSpaces;
         return v.boolean() != nullptr;
     },
     true},
    {"editor.closePairs", "true",
     "Whether typing an opening bracket or quote also adds the closing one.",
     "true or false",
     [](const Json& v, Settings& s) {
         s.closePairs = v.boolean() ? *v.boolean() : s.closePairs;
         return v.boolean() != nullptr;
     }},
    {"editor.minimap", "true",
     "Whether there's a small picture of the file beside its text. Panes too\n"
     "narrow for it don't have one.",
     "true or false",
     [](const Json& v, Settings& s) {
         s.minimap = v.boolean() ? *v.boolean() : s.minimap;
         return v.boolean() != nullptr;
     }},
    {"editor.caretBlink", "true", "Whether the caret blinks.", "true or false",
     [](const Json& v, Settings& s) {
         s.caretBlink = v.boolean() ? *v.boolean() : s.caretBlink;
         return v.boolean() != nullptr;
     }},
    {"languages.servers", "true",
     "Whether language servers are started: programs such as clangd, that find\n"
     "errors. A project can only turn them off.",
     "true or false",
     [](const Json& v, Settings& s) {
         s.languageServers = s.languageServers && (!v.boolean() || *v.boolean());
         return v.boolean() != nullptr;
     },
     true},
    {"languages.renameInComments", "false",
     "Whether a rename starts with comments and strings included. Alt+C\n"
     "switches it for one rename.",
     "true or false",
     [](const Json& v, Settings& s) {
         s.renameInComments = v.boolean() ? *v.boolean() : s.renameInComments;
         return v.boolean() != nullptr;
     }},
    {"cpp.buildFolder", "\"\"",
     "The folder with the compile_commands.json that clangd goes by, seen from\n"
     "the project's. If it's empty, the one that was written last is used.",
     "the name of a folder",
     [](const Json& v, Settings& s) {
         s.buildFolder = v.string() ? *v.string() : s.buildFolder;
         return v.string() != nullptr;
     },
     true},
    {"window.font", "\"system\"",
     "The font of menus, tabs and panels: the name of an installed one, or\n"
     "\"system\" for the desktop's own.",
     "the name of a font", [](const Json& v, Settings& s) { return setText(v, s.interfaceFont); }},
    {"window.titleBar", "\"osmium\"",
     "Who draws the title bar: \"osmium\" (with the menu in it), or \"system\"\n"
     "for the desktop's own (with the menu below it).",
     "\"osmium\" or \"system\"",
     [](const Json& v, Settings& s) {
         if (!v.string() || (*v.string() != "osmium" && *v.string() != "system"))
         {
             return false;
         }
         s.ownTitleBar = *v.string() == "osmium";
         return true;
     }},
    {"window.cornerRadius", "6",
     "How round the window's corners are with Osmium's title bar: 0 (square) to 32.\n"
     "Windows has its own size for this, so there only 0 makes a difference.",
     "a number from 0 to 32", [](const Json& v, Settings& s) { return setNumber(v, 0, 32, s.cornerRadius); }},
    {"window.reopenLast", "false",
     "Whether Osmium starts with the folder that was open last, instead of the\n"
     "list of recent ones. Not if that folder is open already.",
     "true or false",
     [](const Json& v, Settings& s) {
         s.reopenLast = v.boolean() ? *v.boolean() : s.reopenLast;
         return v.boolean() != nullptr;
     }},
};

} // namespace

std::vector<std::string> readSettings(const Json& file, Settings& settings, SettingsOf whose)
{
    if (!file.object())
    {
        return {std::format("line {}: expected settings, in {{ }}", file.line())};
    }
    std::vector<std::string> problems;
    for (const auto& [name, value] : *file.object())
    {
        auto setting = std::ranges::find(settingList, name, &Setting::name);
        if (setting == std::end(settingList) && name.contains('.'))
        {
            continue;
        }
        if (setting == std::end(settingList))
        {
            problems.push_back(std::format("line {}: there's no setting called \"{}\"", value.line(), name));
        }
        else if (whose == SettingsOf::Project && !setting->forProjects)
        {
            problems.push_back(std::format("line {}: \"{}\" can't be set for a project, only in your own settings",
                                           value.line(), name));
        }
        else if (!setting->set(value, settings))
        {
            problems.push_back(std::format("line {}: \"{}\" must be {}", value.line(), name, setting->expected));
        }
    }
    return problems;
}

bool isOwnSetting(std::string_view name)
{
    return std::ranges::contains(settingList, name, &Setting::name);
}

bool beginsLikeOwnSetting(std::string_view name)
{
    std::string_view group = name.substr(0, name.find('.'));
    return std::ranges::any_of(settingList, [&](const Setting& setting) {
        return setting.name.contains('.') && setting.name.substr(0, setting.name.find('.')) == group;
    });
}

std::vector<std::string> readPluginSettings(const Json& file, std::span<const PluginSettings> plugins,
                                            Json::Object& values, SettingsOf whose)
{
    std::vector<std::string> problems;
    for (const auto& [name, value] : file.object() ? *file.object() : Json::Object())
    {
        if (!name.contains('.') || isOwnSetting(name))
        {
            continue;
        }
        auto plugin = std::ranges::find(plugins, name.substr(0, name.find('.')), &PluginSettings::plugin);
        if (plugin == plugins.end() && !beginsLikeOwnSetting(name))
        {
            logInfo("line {} of settings.json: there's no plugin for \"{}\"", value.line(), name);
            continue;
        }
        const PluginSetting* setting = nullptr;
        if (plugin != plugins.end())
        {
            auto found = std::ranges::find(plugin->settings, name, &PluginSetting::name);
            setting = found != plugin->settings.end() ? &*found : nullptr;
        }
        if (!setting)
        {
            problems.push_back(std::format("line {}: there's no setting called \"{}\"", value.line(), name));
        }
        else if (whose == SettingsOf::Project && !setting->forProjects)
        {
            problems.push_back(std::format("line {}: \"{}\" can't be set for a project, only in your own settings",
                                           value.line(), name));
        }
        else if (!setting->takes(value))
        {
            problems.push_back(std::format("line {}: \"{}\" must be {}", value.line(), name, setting->expected()));
        }
        else if (auto entry = std::ranges::find(values, name, &Json::Member::first); entry != values.end())
        {
            entry->second = value;
        }
    }
    return problems;
}

std::string newSettingsFile(SettingsOf whose)
{
    std::string text = whose == SettingsOf::Project ? R"(// This project's settings, instead of your own ones. They apply as soon as
// this file is saved.
)" : R"(// Your settings. They apply as soon as this file is saved.
)";
    text += R"(//
// These are the defaults: to change one, remove the // in front of it.
{
)";
    for (const Setting& setting : settingList)
    {
        if (whose == SettingsOf::Project && !setting.forProjects)
        {
            continue;
        }
        if (!setting.description.empty()) // without one, it goes with the one before
        {
            text += "\n    // ";
            for (char c : setting.description)
            {
                text += c;
                text += c == '\n' ? "    // " : "";
            }
            text += "\n";
        }
        text += std::format("    // \"{}\": {},\n", setting.name, setting.normal);
    }
    return text + "}\n";
}

} // namespace osmium::editor
