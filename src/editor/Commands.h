#pragma once

// Everything Osmium can be told to do, by name: what shortcuts are bound
// to, and (soon) what the command palette lists. A command is carried out
// by the first widget from the focus up that knows it (Widget::runCommand),
// and otherwise by the app.

#include "ui/Keymap.h"

#include <span>
#include <string>
#include <string_view>

namespace osmium::editor {

struct Command
{
    std::string_view name;  // "edit.undo": for key files; never changes once released
    std::string_view title; // "Undo": for people
    bool repeats = false;   // holding its shortcut down runs it again and again
};

std::span<const Command> commands();
const Command* findCommand(std::string_view name); // null if there's none
// Whether it begins like one of these, up to the ".": then it can't be a
// plugin's (Plugins.h).
bool isOwnCommand(std::string_view name);

// The key contexts: a file's text, any one-line text field, the command
// palette and quick open (the list; what's typed goes to the field in it), an
// open menu, and the file tree (or while a name is typed in it, "naming"),
// the find box (or its second field, "replace"), and the Search panel (or
// what it has found, "results"), the Problems panel, the
// References panel, the Plugins panel, and the start screen.
constexpr std::string_view editorContext = "editor";
constexpr std::string_view fieldContext = "field";
constexpr std::string_view paletteContext = "palette";
constexpr std::string_view menuContext = "menu";
constexpr std::string_view treeContext = "tree";
constexpr std::string_view namingContext = "naming";
constexpr std::string_view findContext = "find";
constexpr std::string_view replaceContext = "replace";
constexpr std::string_view searchContext = "search";
constexpr std::string_view resultsContext = "results";
constexpr std::string_view problemsContext = "problems";
constexpr std::string_view referencesContext = "references";
constexpr std::string_view pluginsContext = "plugins";
constexpr std::string_view startContext = "start"; // the start screen
bool isKeyContext(std::string_view name);

// The built-in shortcuts.
ui::Keymap defaultKeymap();
// What a new key file starts out as: how to write one, no bindings, and a
// list of the built-in ones.
std::string newKeyFile();

} // namespace osmium::editor
