#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "editor/Commands.h"
#include "editor/Menu.h"
#include "ui/Keymap.h"

#include <algorithm>
#include <optional>
#include <string_view>
#include <vector>

using namespace osmium::editor;
using Kind = MenuRow::Kind;

TEST_CASE("menu: every entry is a command, and lines only separate")
{
    for (const Menu& menu : menus())
    {
        CAPTURE(menu.title);
        REQUIRE(!menu.commands.empty());
        CHECK(!menu.commands.front().empty());
        CHECK(!menu.commands.back().empty());
        for (std::string_view name : menu.commands)
        {
            CAPTURE(name);
            CHECK((name.empty() || findCommand(name) != nullptr));
        }
        CHECK(std::ranges::adjacent_find(menu.commands, [](auto a, auto b) { return a.empty() && b.empty(); }) ==
              menu.commands.end());
    }
}

TEST_CASE("menu: rows have the commands' titles; folded, all are there under headings")
{
    osmium::ui::Keymap keymap;
    std::vector<MenuRow> file = menuRows(menus()[0], keymap, {});
    CHECK(file.size() == menus()[0].commands.size());
    CHECK(file[0].title == findCommand("file.open")->title);
    CHECK(file[0].keys.empty()); // no shortcuts in this keymap
    CHECK(file[2].kind == Kind::Line);

    std::vector<MenuRow> all = foldedMenuRows(keymap, {});
    size_t expected = 0;
    for (const Menu& menu : menus())
    {
        expected += 1 + menu.commands.size();
    }
    CHECK(all.size() == expected);
    CHECK(all[0].kind == Kind::Heading);
    CHECK(all[0].title == "File");
}

TEST_CASE("menu: the opened folder can't be renamed or deleted from the file tree's")
{
    for (bool topmost : {true, false})
    {
        const Menu& menu = fileTreeMenu(topmost);
        CHECK(std::ranges::contains(menu.commands, "files.rename") == !topmost);
        CHECK(std::ranges::contains(menu.commands, "files.delete") == !topmost);
        CHECK(menuRows(menu, defaultKeymap(), {}).size() == menu.commands.size()); // all are commands
    }
}

TEST_CASE("menu: moving through it skips lines and headings, and wraps")
{
    std::vector<MenuRow> rows = {{Kind::Heading, "", "H", ""}, {Kind::Command, "a", "A", ""},
                                 {Kind::Line, "", "", ""},     {Kind::Command, "b", "B", ""}};
    CHECK(nextCommandRow(rows, std::nullopt, true) == 1);
    CHECK(nextCommandRow(rows, std::nullopt, false) == 3);
    CHECK(nextCommandRow(rows, 1, true) == 3);
    CHECK(nextCommandRow(rows, 3, true) == 1);
    CHECK(nextCommandRow(rows, 1, false) == 3);
    CHECK(nextCommandRow({}, std::nullopt, true) == std::nullopt);
    rows.resize(1);
    CHECK(nextCommandRow(rows, std::nullopt, false) == std::nullopt);
}

TEST_CASE("menu: window buttons in the desktop's order")
{
    using enum WindowButton;
    using Buttons = std::vector<WindowButton>;
    ButtonLayout kde = readButtonLayout("[Settings]\ngtk-decoration-layout=icon:minimize,maximize,close\nother=1\n");
    CHECK(kde.left.empty());
    CHECK(kde.right == Buttons{Minimize, Maximize, Close});
    ButtonLayout mac = readButtonLayout("gtk-decoration-layout = close,minimize:menu \r\n");
    CHECK(mac.left == Buttons{Close, Minimize});
    CHECK(mac.right.empty());
    for (std::string_view none : {"", "[Settings]\n", "gtk-decoration-layout=", "gtk-decoration-layout=icon:", "="})
    {
        CAPTURE(none);
        CHECK(readButtonLayout(none).right == Buttons{Minimize, Maximize, Close});
    }
    CHECK(readButtonLayout("gtk-decoration-layout=:close,close").right == Buttons{Close});
}
