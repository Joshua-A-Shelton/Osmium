#pragma once

// What's in the menu (spec §10.5): commands, by name, each with its title
// and current shortcut. MenuPopup.h draws one that's open. GPU-free, so
// it's unit tested.

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace osmium::ui {
class Keymap;
}

namespace osmium::editor {

struct Menu
{
    std::string_view title;
    std::span<const std::string_view> commands; // "" for a line between groups
};

// The main menu, from left to right.
std::span<const Menu> menus();

// What a right click in the file tree opens: for the topmost folder, or for
// what's in it.
const Menu& fileTreeMenu(bool topmost);

struct MenuRow
{
    enum class Kind
    {
        Command,
        Heading, // the title of a menu, when they're all in one list
        Line,
    };
    Kind kind = Kind::Command;
    std::string command; // its name
    std::string title;
    std::string keys; // its shortcut, or ""
};

// One menu's rows. `contexts` are those around the focus: they decide which
// shortcuts apply.
std::vector<MenuRow> menuRows(const Menu& menu, const ui::Keymap& keymap, std::span<const std::string_view> contexts);
// All the menus in one list, under headings: for a window too narrow to
// show their titles.
std::vector<MenuRow> foldedMenuRows(const ui::Keymap& keymap, std::span<const std::string_view> contexts);

// The next command below `from` (or above it), going on at the other end.
// From nothing: the first, or the last. Nothing if there are no commands.
std::optional<size_t> nextCommandRow(std::span<const MenuRow> rows, std::optional<size_t> from, bool down);

// The buttons in a title bar, as the desktop arranges them.
enum class WindowButton
{
    Minimize,
    Maximize,
    Close,
};
struct ButtonLayout
{
    std::vector<WindowButton> left;
    std::vector<WindowButton> right;
    bool operator==(const ButtonLayout&) const = default;
};
// From GTK's settings.ini, which KDE keeps in line with its own setting:
// gtk-decoration-layout=icon:minimize,maximize,close (left and right of the
// colon). All three on the right if it doesn't say.
ButtonLayout readButtonLayout(std::string_view gtkSettings);

} // namespace osmium::editor
