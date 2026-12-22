#include "editor/Settings.h"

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
};

constexpr Setting settingList[] = {
    {"theme", "\"system\"",
     "The theme: \"dark\", \"light\", the name of a file in the themes folder,\n"
     "or \"system\" to follow the desktop's light or dark.",
     "the name of a theme", [](const Json& v, Settings& s) { return setText(v, s.theme); }},
    {"theme.light", "\"light\"", "Which theme \"system\" uses when the desktop is light, and when it's dark.",
     "the name of a theme", [](const Json& v, Settings& s) { return setText(v, s.lightTheme); }},
    {"theme.dark", "\"dark\"", "", "the name of a theme",
     [](const Json& v, Settings& s) { return setText(v, s.darkTheme); }},
    {"editor.fontSize", "14", "The text's size, in pixels (before the display's scaling): 6 to 72.",
     "a number from 6 to 72", [](const Json& v, Settings& s) { return setNumber(v, 6, 72, s.fontSize); }},
    {"editor.lineHeight", "1.4", "The height of a line, as a multiple of the text's size: 1 to 3.",
     "a number from 1 to 3", [](const Json& v, Settings& s) { return setNumber(v, 1, 3, s.lineHeight); }},
    {"editor.tabWidth", "4", "How many columns a tab takes, and how many spaces the Tab key types: 1 to 16.",
     "a whole number from 1 to 16",
     [](const Json& v, Settings& s) {
         double width = 0;
         if (!setNumber(v, 1, 16, width) || width != std::floor(width))
         {
             return false;
         }
         s.tabWidth = static_cast<size_t>(width);
         return true;
     }},
    {"editor.caretBlink", "true", "Whether the caret blinks.", "true or false",
     [](const Json& v, Settings& s) {
         s.caretBlink = v.boolean() ? *v.boolean() : s.caretBlink;
         return v.boolean() != nullptr;
     }},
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
};

} // namespace

std::vector<std::string> readSettings(const Json& file, Settings& settings)
{
    if (!file.object())
    {
        return {std::format("line {}: expected settings, in {{ }}", file.line())};
    }
    std::vector<std::string> problems;
    for (const auto& [name, value] : *file.object())
    {
        auto setting = std::ranges::find(settingList, name, &Setting::name);
        if (setting == std::end(settingList))
        {
            problems.push_back(std::format("line {}: there's no setting called \"{}\"", value.line(), name));
        }
        else if (!setting->set(value, settings))
        {
            problems.push_back(std::format("line {}: \"{}\" must be {}", value.line(), name, setting->expected));
        }
    }
    return problems;
}

std::string newSettingsFile()
{
    std::string text = R"(// Your settings. They apply as soon as this file is saved.
//
// These are the defaults: to change one, remove the // in front of it.
{
)";
    for (const Setting& setting : settingList)
    {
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
