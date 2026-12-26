#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "editor/Commands.h"
#include "editor/PaletteList.h"
#include "ui/Keymap.h"

#include <string>
#include <vector>

using namespace osmium::editor;

namespace {

std::string titles(const PaletteList& list)
{
    std::string out;
    for (size_t i = 0; i < list.rows().size(); ++i)
    {
        out += (i == 0 ? "" : ", ") + list.rows()[i].title;
    }
    return out;
}

} // namespace

TEST_CASE("palette: filtering and order")
{
    PaletteList list({{"c", "Copy", ""}, {"sa", "Save As", ""}, {"s", "Save", ""}, {"sw", "Swap Lines", ""}});
    CHECK(titles(list) == "Copy, Save As, Save, Swap Lines");
    list.setQuery("save");
    CHECK(titles(list) == "Save, Save As"); // equally good: the shorter first
    CHECK(list.rows()[0].titleMatches == std::vector<size_t>{0, 1, 2, 3});
    list.setQuery("sa");
    CHECK(titles(list) == "Save, Save As, Swap Lines");
    list.setQuery("xyz");
    CHECK(list.rows().empty());
    list.moveSelection(1); // nothing to move through
    list.setQuery("");
    CHECK(titles(list) == "Copy, Save As, Save, Swap Lines");
}

TEST_CASE("palette: moving the selection")
{
    PaletteList list({{"a", "A", ""}, {"b", "B", ""}, {"c", "C", ""}, {"d", "D", ""}});
    CHECK(list.selected() == 0);
    list.moveSelection(-1);
    CHECK(list.selected() == 3); // round to the other end
    list.moveSelection(1);
    CHECK(list.selected() == 0);
    list.moveSelection(10);
    CHECK(list.selected() == 3); // a page stops at the end
    list.moveSelection(-10);
    CHECK(list.selected() == 0);
    list.select(2);
    list.select(9); // no such row
    CHECK(list.selected() == 2);
    list.setQuery("b");
    CHECK(list.selected() == 0); // the best match
}

TEST_CASE("palette: lists every command, the recent ones first")
{
    osmium::ui::Keymap keymap = defaultKeymap();
    std::vector<std::string> recent = {"edit.undo", "file.close"};
    std::vector<std::string_view> contexts = {"editor"};
    std::vector<PaletteEntry> entries = paletteEntries(recent, keymap, contexts);
    REQUIRE(entries.size() > 10);
    CHECK(entries[0].title == "Undo");
    CHECK(entries[0].keys == "Ctrl+Z");
    CHECK(entries[1].title == "Close Tab");
    size_t listed = 0;
    for (const Command& command : commands())
    {
        listed += command.name.starts_with("palette.") || command.name.starts_with("menu.") ||
                          command.name.starts_with("tree.") || command.name.starts_with("naming.") ||
                          command.name.starts_with("results.") || command.name.starts_with("start.") ||
                          command.name.starts_with("rename.")
                      ? 0
                      : 1;
    }
    CHECK(entries.size() == listed);
    for (size_t i = 3; i < entries.size(); ++i)
    {
        CHECK(entries[i - 1].title <= entries[i].title);
    }
}
