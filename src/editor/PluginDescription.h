#pragma once

// What a plugin adds to Osmium, as its plugin.json says (spec §9.5). It's
// read without starting anything:
//
//   {
//       "name": "Hello",
//       "version": "0.1",
//       "author": "Josh",
//       "description": "Says hello.",
//       "api": 1,
//       "assembly": "Hello.dll",
//       "commands": {
//           "hello.greet": { "title": "Say Hello", "keys": "Ctrl+Alt+H", "context": "editor" }
//       },
//       "settings": {
//           "hello.greeting": { "default": "Hello!", "description": "What it says." }
//       }
//   }
//
// A plugin is known by the name of its folder, "hello" here, and its commands
// and settings begin with that. One in development is in a build folder, and
// says its name itself: "id": "hello". "keys" and "context" mean what they do
// in keys.json. A setting's default gives its type; a text may be limited to
// "choices", a number by "minimum" and "maximum". Only with "projects": true
// may a project set it.

#include "core/Json.h"
#include "ui/Keymap.h"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace osmium::editor {

// Of what plugins use of Osmium. It goes up with each addition.
constexpr int pluginApi = 1;

struct PluginCommand
{
    std::string name;                // "hello.greet"
    std::string title;               // "Say Hello"
    std::vector<ui::KeyStroke> keys; // may be empty
    std::string context;             // the same
    bool operator==(const PluginCommand&) const = default;
};

struct PluginSetting
{
    std::string name; // "hello.greeting"
    Json normal;      // the default: text, a number, true or false, or a list of texts
    std::string description;
    std::vector<std::string> choices; // if there are any, a text must be one
    std::optional<double> minimum;
    std::optional<double> maximum;
    bool forProjects = false;

    bool takes(const Json& value) const;
    std::string expected() const; // for messages: "must be ..."
    bool operator==(const PluginSetting& other) const;
};

struct PluginDescription
{
    std::string id; // its folder's name
    std::filesystem::path folder;
    std::string name; // for people
    std::string version;
    std::string author;
    std::string description;
    int api = 0;
    std::string assembly; // a file in the folder
    std::vector<PluginCommand> commands;
    std::vector<PluginSetting> settings;
};

// Why a plugin can't be called that; empty if it can. `what`: where the name is
// from, for the message.
std::string wrongPluginName(std::string_view id, std::string_view what = "its folder's name");

// Nothing if there's a mistake: then `problem` says which, with its line.
// `unknown` gets the fields that this Osmium doesn't know. With a higher "api"
// than pluginApi, only the name is read.
std::optional<PluginDescription> readPlugin(const Json& file, std::string_view id, std::string& problem,
                                            std::vector<std::string>& unknown);

} // namespace osmium::editor
