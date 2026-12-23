#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "TextHelpers.h"

#include "editor/Indentation.h"
#include "editor/IndentationList.h"

#include <string_view>

using namespace osmium::editor;
using namespace osmium::editor::testing;

namespace {

std::string found(std::string_view text)
{
    std::optional<FoundIndentation> indentation = findIndentation(text);
    return indentation ? indentationName({indentation->tabs, indentation->width}) : "unclear";
}

} // namespace

TEST_CASE("indentation: found by a file's lines")
{
    CHECK(found("") == "unclear");
    CHECK(found("a\nb\n") == "unclear");
    CHECK(found("a {\n\tb;\n}\n") == "Tabs");
    CHECK(found("a {\n  b {\n    c;\n  }\n}\n") == "2 spaces");
    CHECK(found("a {\r\n    b {\r\n        c;\r\n    }\r\n}\r\n") == "4 spaces");
    // Comments' stars, and text lined up with something, are rare steps.
    CHECK(found("/*\n * a\n * b\n */\nf {\n    a(b,\n      c);\n    d;\n}\ng {\n    e;\n}\n") == "4 spaces");
    CHECK(found("/*\n * a\n */\n") == "unclear");
    CHECK(found("a\n\n    \n   \t\nb") == "unclear"); // blank lines
    CHECK(found("a\n\tb\n\tc\n    d\n") == "Tabs");
}

TEST_CASE("indentation: names, and levels")
{
    CHECK(indentationNamed("Tabs")->tabs);
    CHECK(indentationNamed("3 spaces")->width == 3);
    CHECK(indentationNamed("1 space")->width == 1);
    CHECK(!indentationNamed("x"));
    CHECK(Indentation{true, 4}.upTo(10) == "\t\t  ");
    CHECK(Indentation{false, 4}.upTo(3) == "   ");
    CHECK(Indentation{false, 2}.level() == "  ");
}

TEST_CASE("indentation: a file's own, or else the settings'")
{
    Buffer buffer = makeBuffer("a");
    CHECK(buffer.indentation() == Indentation{false, 4});
    buffer.setSpacesUsually(false);
    buffer.setTabWidth(8);
    CHECK(buffer.indentation() == Indentation{true, 8});
    TextState state(buffer);
    state.insertTab();
    CHECK(textOf(buffer) == "\ta");
    buffer.setIndentation({.width = 2});
    CHECK(buffer.indentation() == Indentation{false, 2});
    state.moveToEnd(false);
    state.insertTab();
    CHECK(textOf(buffer) == "\ta ");
}

TEST_CASE("indentation list: starts at the file's own")
{
    IndentationList list({true, 4});
    CHECK(list.rows().size() == 9);
    CHECK(list.rows()[list.selected()].choice == "Tabs");
    IndentationList spaces({false, 2});
    CHECK(spaces.rows()[spaces.selected()].choice == "2 spaces");
    spaces.setQuery("8");
    REQUIRE(spaces.rows().size() == 1);
    CHECK(spaces.rows()[0].choice == "8 spaces");
}
