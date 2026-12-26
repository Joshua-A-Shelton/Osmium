#include "editor/Commands.h"

#include <algorithm>
#include <format>
#include <utility>

namespace osmium::editor {

namespace {

constexpr bool repeats = true;

#if defined(_WIN32)
constexpr std::string_view deleteTitle = "Move to Recycle Bin";
#else
constexpr std::string_view deleteTitle = "Move to Trash";
#endif

constexpr Command commandList[] = {
    {"file.open", "Open File"},
    {"project.open", "Open Folder"},
    {"project.openRecent", "Open Recent Folder"},
    {"project.new", "New Project"},
    {"file.save", "Save"},
    {"file.saveAs", "Save As"},
    {"file.encoding", "Change Encoding"},
    {"file.indentation", "Change Indentation"},
    {"file.close", "Close Tab"},
    {"file.nextRecent", "Next Recent File", repeats},
    {"file.previousRecent", "Previous Recent File", repeats},
    {"pane.splitRight", "Split Pane Right"},
    {"pane.splitDown", "Split Pane Down"},
    {"pane.focusLeft", "Go to Pane on the Left"},
    {"pane.focusRight", "Go to Pane on the Right"},
    {"pane.focusUp", "Go to Pane Above"},
    {"pane.focusDown", "Go to Pane Below"},
    {"tab.moveLeft", "Move Tab Left"},
    {"tab.moveRight", "Move Tab Right"},
    {"tab.moveUp", "Move Tab Up"},
    {"tab.moveDown", "Move Tab Down"},
    {"tab.toNewWindow", "Move Tab to New Window"},
    {"tab.toNextWindow", "Move Tab to Next Window"},
    {"file.quickOpen", "Quick Open"},
    {"files.toggle", "Show or Hide Files"},
    {"minimap.toggle", "Show or Hide Minimap"},
    {"files.focus", "Go to Files"},
    {"go.definition", "Go to Definition"},
    {"go.references", "Go to References"},
    {"go.implementations", "Go to Implementations"},
    {"go.back", "Go Back", repeats},
    {"go.forward", "Go Forward", repeats},
    {"code.documentation", "Show Documentation"},
    {"code.suggestions", "Show Suggestions"},
    {"code.rename", "Rename"},
    {"code.undoRename", "Undo Rename"},
    {"problems.toggle", "Show or Hide Problems"},
    {"problems.next", "Next Problem", repeats},
    {"problems.previous", "Previous Problem", repeats},
    {"problems.leave", "Problems: Back to Text"},
    {"references.toggle", "Show or Hide References"},
    {"references.leave", "References: Back to Text"},
    {"servers.restart", "Restart Language Servers"},
    {"plugins.restart", "Restart Plugins"},
    {"plugins.toggle", "Show or Hide Plugins"},
    {"plugins.addFolder", "Plugins: Add Folder..."},
    {"plugins.turnOnOff", "Plugins: Turn On or Off"},
    {"plugins.reload", "Plugins: Reload"},
    {"plugins.openFolder", "Plugins: Open Folder"},
    {"plugins.settings", "Plugins: Open Settings"},
    {"plugins.remove", "Plugins: Remove"},
    {"plugins.leave", "Plugins: Back to Text"},
    {"files.newFile", "New File"},
    {"files.newFolder", "New Folder"},
    {"files.rename", "Rename"},
    {"files.delete", deleteTitle},
    {"keys.edit", "Edit Keyboard Shortcuts"},
    {"settings.edit", "Edit Settings"},
    {"project.settings", "Edit Project Settings"},
    {"theme.edit", "Edit Theme"},
    {"language.edit", "Edit Language"},
    {"window.close", "Close Window"},

    // The menu's, the palette's and the file tree's own; the palette doesn't
    // list these.
    {"menu.open", "Open Menu"},
    {"menu.run", "Run Selected"},
    {"menu.close", "Close"},
    {"menu.up", "Up", repeats},
    {"menu.down", "Down", repeats},
    {"menu.left", "Previous Menu", repeats},
    {"menu.right", "Next Menu", repeats},
    {"palette.show", "Show Commands"},
    {"palette.run", "Choose Selected"},
    {"palette.close", "Close"},
    {"palette.up", "Up", repeats},
    {"palette.down", "Down", repeats},
    {"palette.pageUp", "Page Up", repeats},
    {"palette.pageDown", "Page Down", repeats},
    {"tree.up", "Up", repeats},
    {"tree.down", "Down", repeats},
    {"tree.pageUp", "Page Up", repeats},
    {"tree.pageDown", "Page Down", repeats},
    {"tree.first", "To the Top"},
    {"tree.last", "To the Bottom"},
    {"tree.expand", "Expand Folder", repeats},
    {"tree.collapse", "Collapse Folder", repeats},
    {"tree.open", "Open Selected"},
    {"tree.leave", "Back to Text"},
    {"naming.accept", "Use This Name"},
    {"naming.cancel", "Cancel"},

    {"find.show", "Find"},
    {"find.showReplace", "Find and Replace"},
    {"find.next", "Find Next", repeats},
    {"find.previous", "Find Previous", repeats},
    {"find.replace", "Replace", repeats},
    {"find.replaceAll", "Replace All"},
    {"find.matchCase", "Find: Match Case"},
    {"find.wholeWords", "Find: Whole Words"},
    {"find.regex", "Find: Regular Expression"},
    {"find.inSelection", "Find: In Selection"},
    {"find.toggleReplace", "Find: Show or Hide Replacing"},
    {"find.otherField", "Find: Other Field"},
    {"find.close", "Close Find"},

    {"search.show", "Find in Files"},
    {"search.showReplace", "Replace in Files"},
    {"search.toggle", "Show or Hide Search"},
    {"search.next", "Next Result", repeats},
    {"search.previous", "Previous Result", repeats},
    {"search.undoReplace", "Undo Replace in Files"},
    {"search.run", "Search: Search Again"},
    {"search.matchCase", "Search: Match Case"},
    {"search.wholeWords", "Search: Whole Words"},
    {"search.regex", "Search: Regular Expression"},
    {"search.toggleReplace", "Search: Show or Hide Replacing"},
    {"search.replaceAll", "Search: Replace All"},
    {"search.otherField", "Search: Other Field"},
    {"search.toResults", "Search: Go to Results"},
    {"search.leave", "Search: Back to Text"},
    // The palette doesn't list these.
    {"results.up", "Up", repeats},
    {"results.down", "Down", repeats},
    {"results.pageUp", "Page Up", repeats},
    {"results.pageDown", "Page Down", repeats},
    {"results.first", "To the Top"},
    {"results.last", "To the Bottom"},
    {"results.expand", "Show the File's Lines", repeats},
    {"results.collapse", "Hide the File's Lines", repeats},
    {"results.open", "Open Selected"},
    {"results.remove", "Leave Out", repeats},
    {"rename.inComments", "Rename: In Comments and Strings"},
    {"start.up", "Up", repeats},
    {"start.down", "Down", repeats},
    {"start.open", "Open Selected"},

    {"edit.undo", "Undo", repeats},
    {"edit.redo", "Redo", repeats},
    {"edit.copy", "Copy"},
    {"edit.cut", "Cut"},
    {"edit.paste", "Paste", repeats},
    {"edit.newline", "Insert Line Break", repeats},
    {"edit.tab", "Insert Tab or Indent Lines", repeats},
    {"edit.outdent", "Outdent Lines", repeats},
    {"edit.comment", "Comment or Uncomment Lines"},
    {"edit.deleteLeft", "Delete Left", repeats},
    {"edit.deleteRight", "Delete Right", repeats},
    {"edit.deleteWordLeft", "Delete Word Left", repeats},
    {"edit.deleteWordRight", "Delete Word Right", repeats},

    {"cursor.left", "Move Left", repeats},
    {"cursor.right", "Move Right", repeats},
    {"cursor.up", "Move Up", repeats},
    {"cursor.down", "Move Down", repeats},
    {"cursor.wordLeft", "Move Word Left", repeats},
    {"cursor.wordRight", "Move Word Right", repeats},
    {"cursor.lineStart", "Move to Line Start", repeats},
    {"cursor.lineEnd", "Move to Line End", repeats},
    {"cursor.pageUp", "Move Page Up", repeats},
    {"cursor.pageDown", "Move Page Down", repeats},
    {"cursor.fileStart", "Move to File Start", repeats},
    {"cursor.fileEnd", "Move to File End", repeats},
    {"cursor.bracket", "Go to Matching Bracket"},
    {"cursor.addAbove", "Add Cursor Above", repeats},
    {"cursor.addBelow", "Add Cursor Below", repeats},
    {"cursor.single", "Back to One Cursor"},

    {"select.all", "Select All"},
    {"select.left", "Select Left", repeats},
    {"select.right", "Select Right", repeats},
    {"select.up", "Select Up", repeats},
    {"select.down", "Select Down", repeats},
    {"select.wordLeft", "Select Word Left", repeats},
    {"select.wordRight", "Select Word Right", repeats},
    {"select.lineStart", "Select to Line Start", repeats},
    {"select.lineEnd", "Select to Line End", repeats},
    {"select.pageUp", "Select Page Up", repeats},
    {"select.pageDown", "Select Page Down", repeats},
    {"select.columnsLeft", "Select Columns Left", repeats},
    {"select.columnsRight", "Select Columns Right", repeats},
    {"select.columnsUp", "Select Columns Up", repeats},
    {"select.columnsDown", "Select Columns Down", repeats},
    {"select.columnsPageUp", "Select Columns Page Up", repeats},
    {"select.columnsPageDown", "Select Columns Page Down", repeats},
    {"select.fileStart", "Select to File Start", repeats},
    {"select.fileEnd", "Select to File End", repeats},

    {"zoom.in", "Zoom In", repeats},
    {"zoom.out", "Zoom Out", repeats},
    {"zoom.textIn", "Zoom In Text Only", repeats},
    {"zoom.textOut", "Zoom Out Text Only", repeats},
    {"zoom.reset", "Reset Zoom"},

    {"scroll.up", "Scroll Up", repeats},
    {"scroll.down", "Scroll Down", repeats},
};

struct DefaultKey
{
    std::string_view keys;
    std::string_view command;
};

constexpr DefaultKey keysEverywhere[] = {
    {"Ctrl+O", "file.open"},
    {"Ctrl+K Ctrl+O", "project.open"},
    {"Ctrl+K Ctrl+R", "project.openRecent"},
    {"Ctrl+K Ctrl+N", "project.new"},
    {"Ctrl+P", "file.quickOpen"},
    {"Ctrl+S", "file.save"},
    {"Ctrl+Shift+S", "file.saveAs"},
    {"Ctrl+K Ctrl+E", "file.encoding"},
    {"Ctrl+K Ctrl+I", "file.indentation"},
    {"Ctrl+W", "file.close"},
    {"Ctrl+Tab", "file.nextRecent"},
    {"Ctrl+Shift+Tab", "file.previousRecent"},
    {"Ctrl+\\", "pane.splitRight"},
    {"Ctrl+K Ctrl+\\", "pane.splitDown"},
    {"Ctrl+K Left", "pane.focusLeft"},
    {"Ctrl+K Right", "pane.focusRight"},
    {"Ctrl+K Up", "pane.focusUp"},
    {"Ctrl+K Down", "pane.focusDown"},
    {"Ctrl+K Shift+Left", "tab.moveLeft"},
    {"Ctrl+K Shift+Right", "tab.moveRight"},
    {"Ctrl+K Shift+Up", "tab.moveUp"},
    {"Ctrl+K Shift+Down", "tab.moveDown"},
    {"Ctrl+K N", "tab.toNewWindow"},
    {"Ctrl+K Shift+N", "tab.toNextWindow"},
    {"Ctrl+B", "files.toggle"},
    {"Ctrl+K Ctrl+M", "minimap.toggle"},
    {"Ctrl+Shift+E", "files.focus"},
    {"Alt+6", "problems.toggle"},
    {"Alt+3", "references.toggle"},
    {"F12", "go.definition"},
    {"Shift+F12", "go.references"},
    {"Ctrl+F12", "go.implementations"},
    {"Ctrl+K Ctrl+Z", "code.undoRename"},
    {"Ctrl+Alt+Left", "go.back"},
    {"Ctrl+Alt+Right", "go.forward"},
    {"F8", "problems.next"},
    {"Shift+F8", "problems.previous"},
    {"Ctrl+K Ctrl+Shift+L", "servers.restart"},
    {"Ctrl+K Ctrl+Shift+X", "plugins.restart"},
    {"Ctrl+Shift+X", "plugins.toggle"},
    {"Ctrl+K Ctrl+S", "keys.edit"},
    {"Ctrl+,", "settings.edit"},
    {"Ctrl+K Ctrl+,", "project.settings"},
    {"Ctrl+K Ctrl+T", "theme.edit"},
    {"Ctrl+K Ctrl+L", "language.edit"},
    {"Ctrl+Shift+P", "palette.show"},
    {"Ctrl+F", "find.show"},
    {"Ctrl+H", "find.showReplace"},
    {"F3", "find.next"},
    {"Shift+F3", "find.previous"},
    {"Ctrl+Shift+F", "search.show"},
    {"Ctrl+Shift+H", "search.showReplace"},
    {"Ctrl+K Ctrl+F", "search.toggle"},
    {"F4", "search.next"},
    {"Shift+F4", "search.previous"},
    {"Ctrl+=", "zoom.in"},
    {"Ctrl+Shift+=", "zoom.in"}, // where + needs Shift
    {"Ctrl+-", "zoom.out"},
    {"Ctrl+K Ctrl+=", "zoom.textIn"},
    {"Ctrl+K Ctrl+Shift+=", "zoom.textIn"},
    {"Ctrl+K Ctrl+-", "zoom.textOut"},
    {"Ctrl+0", "zoom.reset"},
    {"F10", "menu.open"},
    {"Ctrl+Shift+W", "window.close"},
};

// Editing within a line: in a file's text and in one-line fields alike.
constexpr DefaultKey keysInText[] = {
    {"Ctrl+Z", "edit.undo"},
    {"Ctrl+Shift+Z", "edit.redo"},
    {"Ctrl+Y", "edit.redo"},
    {"Ctrl+C", "edit.copy"},
    {"Ctrl+X", "edit.cut"},
    {"Ctrl+V", "edit.paste"},
    {"Backspace", "edit.deleteLeft"},
    {"Shift+Backspace", "edit.deleteLeft"},
    {"Delete", "edit.deleteRight"},
    {"Ctrl+Backspace", "edit.deleteWordLeft"},
    {"Ctrl+Delete", "edit.deleteWordRight"},
    {"Left", "cursor.left"},
    {"Right", "cursor.right"},
    {"Ctrl+Left", "cursor.wordLeft"},
    {"Ctrl+Right", "cursor.wordRight"},
    {"Home", "cursor.lineStart"},
    {"End", "cursor.lineEnd"},
    {"Ctrl+Home", "cursor.fileStart"},
    {"Ctrl+End", "cursor.fileEnd"},
    {"Ctrl+A", "select.all"},
    {"Shift+Left", "select.left"},
    {"Shift+Right", "select.right"},
    {"Ctrl+Shift+Left", "select.wordLeft"},
    {"Ctrl+Shift+Right", "select.wordRight"},
    {"Shift+Home", "select.lineStart"},
    {"Shift+End", "select.lineEnd"},
    {"Ctrl+Shift+Home", "select.fileStart"},
    {"Ctrl+Shift+End", "select.fileEnd"},
};

constexpr DefaultKey keysInEditor[] = {
    {"Enter", "edit.newline"},
    {"Shift+Enter", "edit.newline"},
    {"Tab", "edit.tab"},
    {"Shift+Tab", "edit.outdent"},
    {"Ctrl+/", "edit.comment"},
    {"Ctrl+Space", "code.suggestions"},
    {"Ctrl+K Ctrl+H", "code.documentation"},
    {"F2", "code.rename"},
    {"Alt+C", "rename.inComments"},
    {"Ctrl+Shift+\\", "cursor.bracket"},
    {"Up", "cursor.up"},
    {"Down", "cursor.down"},
    {"PageUp", "cursor.pageUp"},
    {"PageDown", "cursor.pageDown"},
    {"Ctrl+Alt+Up", "cursor.addAbove"},
    {"Ctrl+Alt+Down", "cursor.addBelow"},
    {"Escape", "cursor.single"},
    {"Shift+Up", "select.up"},
    {"Shift+Down", "select.down"},
    {"Shift+PageUp", "select.pageUp"},
    {"Shift+PageDown", "select.pageDown"},
    {"Alt+Shift+Left", "select.columnsLeft"},
    {"Alt+Shift+Right", "select.columnsRight"},
    {"Alt+Shift+Up", "select.columnsUp"},
    {"Alt+Shift+Down", "select.columnsDown"},
    {"Alt+Shift+PageUp", "select.columnsPageUp"},
    {"Alt+Shift+PageDown", "select.columnsPageDown"},
    {"Ctrl+Up", "scroll.up"},
    {"Ctrl+Down", "scroll.down"},
};

constexpr DefaultKey keysInPalette[] = {
    {"Enter", "palette.run"},
    {"Escape", "palette.close"},
    {"Up", "palette.up"},
    {"Down", "palette.down"},
    {"PageUp", "palette.pageUp"},
    {"PageDown", "palette.pageDown"},
};

constexpr DefaultKey keysInMenu[] = {
    {"Enter", "menu.run"},
    {"Escape", "menu.close"},
    {"Up", "menu.up"},
    {"Down", "menu.down"},
    {"Left", "menu.left"},
    {"Right", "menu.right"},
};

constexpr DefaultKey keysInTree[] = {
    {"Up", "tree.up"},
    {"Down", "tree.down"},
    {"PageUp", "tree.pageUp"},
    {"PageDown", "tree.pageDown"},
    {"Home", "tree.first"},
    {"End", "tree.last"},
    {"Right", "tree.expand"},
    {"Left", "tree.collapse"},
    {"Enter", "tree.open"},
    {"Escape", "tree.leave"},
    {"Ctrl+N", "files.newFile"},
    {"Ctrl+Shift+N", "files.newFolder"},
    {"F2", "files.rename"},
    {"Delete", "files.delete"},
};

constexpr DefaultKey keysInStart[] = {
    {"Up", "start.up"},
    {"Down", "start.down"},
    {"Enter", "start.open"},
};

constexpr DefaultKey keysInNaming[] = {
    {"Enter", "naming.accept"},
    {"Escape", "naming.cancel"},
};

// In the find box; Enter in its second field replaces.
constexpr DefaultKey keysInFind[] = {
    {"Enter", "find.next"},
    {"Shift+Enter", "find.previous"},
    {"Down", "find.next"},
    {"Up", "find.previous"},
};
constexpr DefaultKey keysInReplace[] = {
    {"Enter", "find.replace"},
    {"Ctrl+Enter", "find.replaceAll"},
};
constexpr DefaultKey keysInFindBox[] = {
    {"Escape", "find.close"},
    {"Tab", "find.otherField"},
    {"Shift+Tab", "find.otherField"},
    {"Alt+C", "find.matchCase"},
    {"Alt+W", "find.wholeWords"},
    {"Alt+X", "find.regex"},
    {"Alt+S", "find.inSelection"},
    {"Alt+R", "find.toggleReplace"},
};

// In the Search panel's fields.
constexpr DefaultKey keysInSearch[] = {
    {"Enter", "search.run"},
    {"Down", "search.toResults"},
    {"Ctrl+Enter", "search.replaceAll"},
    {"Alt+R", "search.toggleReplace"},
};
constexpr DefaultKey keysInResults[] = {
    {"Up", "results.up"},
    {"Down", "results.down"},
    {"PageUp", "results.pageUp"},
    {"PageDown", "results.pageDown"},
    {"Home", "results.first"},
    {"End", "results.last"},
    {"Right", "results.expand"},
    {"Left", "results.collapse"},
    {"Enter", "results.open"},
    {"Delete", "results.remove"},
    {"Ctrl+Z", "search.undoReplace"},
};
constexpr DefaultKey keysInProblems[] = {
    {"Up", "results.up"},
    {"Down", "results.down"},
    {"PageUp", "results.pageUp"},
    {"PageDown", "results.pageDown"},
    {"Home", "results.first"},
    {"End", "results.last"},
    {"Right", "results.expand"},
    {"Left", "results.collapse"},
    {"Enter", "results.open"},
    {"Escape", "problems.leave"},
};
constexpr DefaultKey keysInPlugins[] = {
    {"Up", "results.up"},
    {"Down", "results.down"},
    {"PageUp", "results.pageUp"},
    {"PageDown", "results.pageDown"},
    {"Home", "results.first"},
    {"End", "results.last"},
    {"Right", "results.expand"},
    {"Left", "results.collapse"},
    {"Enter", "results.open"},
    {"A", "plugins.addFolder"},
    {"Space", "plugins.turnOnOff"},
    {"R", "plugins.reload"},
    {"O", "plugins.openFolder"},
    {"S", "plugins.settings"},
    {"Delete", "plugins.remove"},
    {"Escape", "plugins.leave"},
};
constexpr DefaultKey keysInReferences[] = {
    {"Up", "results.up"},
    {"Down", "results.down"},
    {"PageUp", "results.pageUp"},
    {"PageDown", "results.pageDown"},
    {"Home", "results.first"},
    {"End", "results.last"},
    {"Right", "results.expand"},
    {"Left", "results.collapse"},
    {"Enter", "results.open"},
    {"Delete", "results.remove"},
    {"Escape", "references.leave"},
};
constexpr DefaultKey keysInSearchPanel[] = {
    {"Escape", "search.leave"},
    {"Tab", "search.otherField"},
    {"Shift+Tab", "search.otherField"},
    {"Alt+C", "search.matchCase"},
    {"Alt+W", "search.wholeWords"},
    {"Alt+X", "search.regex"},
};

} // namespace

std::span<const Command> commands()
{
    return commandList;
}

const Command* findCommand(std::string_view name)
{
    auto found = std::ranges::find(commandList, name, &Command::name);
    return found != std::end(commandList) ? found : nullptr;
}

bool isOwnCommand(std::string_view name)
{
    std::string_view group = name.substr(0, name.find('.'));
    return std::ranges::any_of(commandList, [&](const Command& command) {
        return command.name.substr(0, command.name.find('.')) == group;
    });
}

bool isKeyContext(std::string_view name)
{
    return name == editorContext || name == fieldContext || name == paletteContext || name == menuContext ||
           name == treeContext || name == namingContext || name == findContext || name == replaceContext ||
           name == searchContext || name == resultsContext || name == problemsContext || name == referencesContext ||
           name == pluginsContext ||
           name == startContext;
}

ui::Keymap defaultKeymap()
{
    ui::Keymap keymap;
    auto addAll = [&](std::span<const DefaultKey> keys, std::string_view context) {
        for (const DefaultKey& key : keys)
        {
            if (auto parsed = ui::parseKeys(key.keys)) // always: a test checks the tables
            {
                keymap.add({std::move(*parsed), std::string(context), std::string(key.command)});
            }
        }
    };
    addAll(keysEverywhere, "");
    addAll(keysInText, editorContext);
    addAll(keysInEditor, editorContext);
    addAll(keysInText, fieldContext);
    addAll(keysInPalette, paletteContext);
    addAll(keysInMenu, menuContext);
    addAll(keysInTree, treeContext);
    addAll(keysInNaming, namingContext);
    addAll(keysInFind, findContext);
    addAll(keysInReplace, replaceContext);
    addAll(keysInFindBox, findContext);
    addAll(keysInFindBox, replaceContext);
    addAll(keysInSearch, searchContext);
    addAll(keysInResults, resultsContext);
    addAll(keysInProblems, problemsContext);
    addAll(keysInReferences, referencesContext);
    addAll(keysInPlugins, pluginsContext);
    addAll(keysInStart, startContext);
    addAll(keysInSearchPanel, searchContext);
    addAll(keysInSearchPanel, resultsContext);
    return keymap;
}

std::string newKeyFile()
{
    std::string text = R"(// Your keyboard shortcuts. They apply as soon as this file is saved, and
// come before the built-in ones listed below.
//
// "keys" is a shortcut, or several to press one after another. "context"
// may limit it to one place: "editor" (a file's text), "field" (one-line
// text fields), "palette" (the command palette and quick open), "menu" (an
// open menu), "tree" (the file tree), "naming" (while a name is typed
// there), "find" (the find box), "replace" (its second field), "search" (the
// Search panel), "results" (what it has found), "problems" (the Problems
// panel), "references" (the References panel), "plugins" (the Plugins panel) or "start" (the list of recent folders). null as the command removes
// a built-in shortcut.
[
    // { "keys": "Ctrl+D", "command": "edit.deleteRight", "context": "editor" },
    // { "keys": "Ctrl+K Ctrl+W", "command": "file.close" },
    // { "keys": "Ctrl+Y", "command": null },
]

// Built in:
//
)";
    auto add = [&](std::span<const DefaultKey> keys, std::string_view where) {
        for (const DefaultKey& key : keys)
        {
            const Command* command = findCommand(key.command);
            text += std::format("//   {:<18} {:<22} {}{}\n", key.keys, key.command, command ? command->title : "", where);
        }
    };
    add(keysEverywhere, "");
    add(keysInText, " (editor, field)");
    add(keysInEditor, " (editor)");
    add(keysInPalette, " (palette)");
    add(keysInMenu, " (menu)");
    add(keysInTree, " (tree)");
    add(keysInNaming, " (naming)");
    add(keysInFind, " (find)");
    add(keysInReplace, " (replace)");
    add(keysInFindBox, " (find, replace)");
    add(keysInSearch, " (search)");
    add(keysInResults, " (results)");
    add(keysInProblems, " (problems)");
    add(keysInReferences, " (references)");
    add(keysInPlugins, " (plugins)");
    add(keysInStart, " (start)");
    add(keysInSearchPanel, " (search, results)");
    return text;
}

} // namespace osmium::editor
