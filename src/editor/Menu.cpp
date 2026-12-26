#include "editor/Menu.h"

#include "editor/Commands.h"
#include "ui/Keymap.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace osmium::editor {

namespace {

constexpr std::string_view fileMenu[] = {
    "file.open", "project.open", "project.openRecent", "project.new", "", "files.newFile", "files.newFolder", "", "file.save", "file.saveAs", "file.encoding", "file.indentation", "", "settings.edit", "project.settings", "theme.edit", "language.edit", "", "file.close", "window.close",
};
constexpr std::string_view editMenu[] = {
    "edit.undo", "edit.redo", "", "edit.cut", "edit.copy", "edit.paste", "", "select.all", "edit.comment", "", "code.suggestions", "code.documentation", "code.rename", "code.undoRename", "", "find.show", "find.showReplace", "find.next", "find.previous",
    "", "search.show", "search.showReplace", "search.undoReplace",
};
constexpr std::string_view viewMenu[] = {
    "palette.show", "files.toggle", "search.toggle", "problems.toggle", "references.toggle", "plugins.toggle", "minimap.toggle", "", "zoom.in", "zoom.out", "zoom.textIn", "zoom.textOut", "zoom.reset", "", "pane.splitRight", "pane.splitDown", "", "tab.moveLeft", "tab.moveRight",
    "tab.moveUp", "tab.moveDown", "", "tab.toNewWindow", "tab.toNextWindow",
};
constexpr std::string_view goMenu[] = {
    "file.quickOpen", "go.definition", "go.references", "go.implementations", "go.back", "go.forward", "", "file.nextRecent", "file.previousRecent", "files.focus", "", "search.next", "search.previous", "problems.next", "problems.previous", "", "pane.focusLeft", "pane.focusRight", "pane.focusUp", "pane.focusDown",
    "", "cursor.bracket", "cursor.fileStart", "cursor.fileEnd",
};
constexpr std::string_view helpMenu[] = {
    "keys.edit",
};

constexpr std::string_view topFolderCommands[] = {"files.newFile", "files.newFolder"};
constexpr std::string_view fileTreeCommands[] = {"files.newFile", "files.newFolder", "", "files.rename", "files.delete"};
constexpr Menu topFolderMenu = {"Files", topFolderCommands};
constexpr Menu fileMenuInTree = {"Files", fileTreeCommands};

constexpr Menu mainMenu[] = {
    {"File", fileMenu}, {"Edit", editMenu}, {"View", viewMenu}, {"Go", goMenu}, {"Help", helpMenu},
};

std::vector<WindowButton> readButtons(std::string_view names)
{
    std::vector<WindowButton> buttons;
    while (!names.empty())
    {
        std::string_view name = names.substr(0, names.find(','));
        names.remove_prefix(std::min(names.size(), name.size() + 1));
        for (auto [known, button] : {std::pair("minimize", WindowButton::Minimize),
                                     std::pair("maximize", WindowButton::Maximize),
                                     std::pair("close", WindowButton::Close)})
        {
            if (name == known && !std::ranges::contains(buttons, button))
            {
                buttons.push_back(button);
            }
        }
    }
    return buttons;
}

} // namespace

std::span<const Menu> menus()
{
    return mainMenu;
}

const Menu& fileTreeMenu(bool topmost)
{
    return topmost ? topFolderMenu : fileMenuInTree;
}

std::vector<MenuRow> menuRows(const Menu& menu, const ui::Keymap& keymap, std::span<const std::string_view> contexts)
{
    std::vector<MenuRow> rows;
    for (std::string_view name : menu.commands)
    {
        if (name.empty())
        {
            rows.push_back({MenuRow::Kind::Line, {}, {}, {}});
        }
        else if (const Command* command = findCommand(name)) // always: a test checks the menus
        {
            rows.push_back({MenuRow::Kind::Command, std::string(name), std::string(command->title),
                            ui::keysText(keymap.keysFor(name, contexts))});
        }
    }
    return rows;
}

std::vector<MenuRow> foldedMenuRows(const ui::Keymap& keymap, std::span<const std::string_view> contexts)
{
    std::vector<MenuRow> rows;
    for (const Menu& menu : menus())
    {
        rows.push_back({MenuRow::Kind::Heading, {}, std::string(menu.title), {}});
        std::ranges::move(menuRows(menu, keymap, contexts), std::back_inserter(rows));
    }
    return rows;
}

std::optional<size_t> nextCommandRow(std::span<const MenuRow> rows, std::optional<size_t> from, bool down)
{
    size_t count = rows.size();
    size_t at = from.value_or(down ? count - 1 : 0);
    for (size_t step = 0; step < count; ++step)
    {
        at = (at + (down ? 1 : count - 1)) % count;
        if (rows[at].kind == MenuRow::Kind::Command)
        {
            return at;
        }
    }
    return std::nullopt;
}

ButtonLayout readButtonLayout(std::string_view gtkSettings)
{
    constexpr std::string_view key = "gtk-decoration-layout";
    ButtonLayout layout;
    while (!gtkSettings.empty())
    {
        std::string_view line = gtkSettings.substr(0, gtkSettings.find('\n'));
        gtkSettings.remove_prefix(std::min(gtkSettings.size(), line.size() + 1));
        size_t equals = line.find('=');
        auto trimmed = [](std::string_view text) {
            size_t start = text.find_first_not_of(" \t\r");
            return start == std::string_view::npos ? std::string_view()
                                                   : text.substr(start, text.find_last_not_of(" \t\r") - start + 1);
        };
        if (equals != std::string_view::npos && trimmed(line.substr(0, equals)) == key)
        {
            std::string_view value = trimmed(line.substr(equals + 1));
            size_t colon = std::min(value.find(':'), value.size());
            layout.left = readButtons(value.substr(0, colon));
            layout.right = readButtons(value.substr(std::min(value.size(), colon + 1)));
        }
    }
    if (layout.left.empty() && layout.right.empty())
    {
        layout.right = {WindowButton::Minimize, WindowButton::Maximize, WindowButton::Close};
    }
    return layout;
}

} // namespace osmium::editor
