#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "editor/Suggestion.h"

using namespace osmium;
using namespace osmium::editor;

namespace {

Suggestion read(lsp::CompletionItem item)
{
    return suggestionOf(std::move(item), buffer::Rope("one\ntwo"), lsp::PositionEncoding::Utf8);
}

} // namespace

TEST_CASE("suggestions: functions")
{
    Suggestion grow = read({.label = " grow(int by, int most)", .filter = "grow", .type = "void", .documentation = "\nGrows.\n",
                            .kind = 2, .text = "grow(${1:int by}, ${2:int most})", .isSnippet = true});
    CHECK(grow.name == "grow");
    CHECK(grow.parameters == "(int by, int most)");
    CHECK(grow.type == "void");
    CHECK(grow.documentation == "Grows.");
    CHECK(grow.kind == TextKind::Function);
    CHECK(grow.text == "grow()");
    CHECK(grow.cursor == 5);
    CHECK(grow.brackets == 4);
    CHECK(grow.header.empty());

    Suggestion old = read({.label = " old()", .filter = "old", .kind = 2, .text = "old()", .isSnippet = true});
    CHECK(old.text == "old()");
    CHECK(old.cursor == 5); // there's nothing to fill in
    CHECK(old.brackets == 3);
}

TEST_CASE("suggestions: templates, and what needs an #include")
{
    Suggestion make = read({.label = "•make_unique<typename Tp>(Args &&...)", .filter = "make_unique", .kind = 3,
                            .text = "make_unique<${1:typename Tp}>(${2:Args &&...})", .isSnippet = true,
                            .others = {{{{1, 0}, {1, 0}}, "#include <memory>\n"}}});
    CHECK(make.name == "make_unique");
    CHECK(make.text == "make_unique<>()");
    CHECK(make.cursor == 12);
    CHECK(make.brackets == 11);
    CHECK(make.header == "<memory>");
    REQUIRE(make.others.size() == 1);
    CHECK(make.others[0].start == 4);
    CHECK(make.others[0].text == "#include <memory>\n");

    Suggestion plain = read({.label = "•std::bit_xor<typename Tp>", .filter = "bit_xor", .kind = 7, .text = "std::bit_xor<>",
                             .isSnippet = true});
    CHECK(plain.name == "std::bit_xor");
    CHECK(plain.parameters == "<typename Tp>");
    CHECK(plain.kind == TextKind::Type);
    CHECK(plain.text == "std::bit_xor<>");
    CHECK(plain.cursor == 13);
}

TEST_CASE("suggestions: others")
{
    Suggestion file = read({.label = " vector>", .filter = "vector>", .kind = 17, .text = "vector>"});
    CHECK(file.name == "vector>");
    CHECK(file.kind == TextKind::String);
    CHECK(file.cursor == 7);
    CHECK(file.brackets == 7);
    // Dollars, and nested places.
    Suggestion snippet = read({.label = "x", .filter = "x", .kind = 15, .text = "a\\$b${1:c${2:d}e}f$0", .isSnippet = true});
    CHECK(snippet.text == "a$bf");
    CHECK(snippet.cursor == 3);
    CHECK(read({.label = "x", .filter = "x", .text = "$1"}).text == "$1"); // it isn't one
}
