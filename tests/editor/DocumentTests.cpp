#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "editor/Document.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace std::literals;
using osmium::editor::columnsOf;

TEST_CASE("columns: tabs reach the next tab stop")
{
    CHECK(columnsOf("a\tb"sv, 4) == 5);
    CHECK(columnsOf("abcd\t"sv, 4) == 8); // at a stop: a whole stop further
    CHECK(columnsOf("\t\t"sv, 4) == 8);
    CHECK(columnsOf("ab\t"sv, 8) == 8);
}

TEST_CASE("columns: only a CRLF's '\\r' takes no column")
{
    CHECK(columnsOf("x\r"sv, 4) == 1);
    CHECK(columnsOf("x\ry"sv, 4) == 3); // a '\r' mid-line is drawn, so it counts
    CHECK(columnsOf("\r"sv, 4) == 0);
}

TEST_CASE("columns: one per character, and one per invalid byte")
{
    CHECK(columnsOf("caf\xc3\xa9"sv, 4) == 4);       // é: two bytes, one column
    CHECK(columnsOf("\xf0\x9f\x98\x80"sv, 4) == 1);  // emoji: one, until wide characters
    CHECK(columnsOf("\xff\xfe"sv, 4) == 2);          // each invalid byte is a U+FFFD
    CHECK(columnsOf("[\xc3]"sv, 4) == 3);            // a cut-off sequence
    CHECK(columnsOf("\x80\x80"sv, 4) == 2);          // stray continuation bytes
    CHECK(columnsOf(""sv, 4) == 0);
}

TEST_CASE("columns: nextCharacter places each character where columnsOf counts it")
{
    std::string_view line = "a\t\xc3\xa9\xff\r"sv;
    size_t offset = 0;
    size_t column = 0;
    std::u32string characters;
    std::vector<size_t> starts;
    while (offset < line.size())
    {
        osmium::editor::LineCharacter placed = osmium::editor::nextCharacter(line, offset, column, 4);
        characters += placed.character;
        starts.push_back(placed.column);
        column += placed.width;
    }
    CHECK(characters == U"a\té�\r");
    CHECK(starts == std::vector<size_t>{0, 1, 4, 5, 6});
    CHECK(column == columnsOf(line, 4));
}

TEST_CASE("document: loading measures the widest line")
{
    std::filesystem::path path = std::filesystem::temp_directory_path() / "osmium-document-test.txt";
    {
        std::ofstream file(path, std::ios::binary);
        file << "short\r\n\tindented\r\nthe longest line here\nlast";
    }
    osmium::Result<osmium::editor::Document> loaded = osmium::editor::loadDocument(path, 4);
    std::filesystem::remove(path);
    REQUIRE(loaded);
    CHECK(loaded->text.lineCount() == 4);
    CHECK(loaded->widestLine == 21);
    CHECK(loaded->path == path);
}

TEST_CASE("document: a missing file is an error, not a crash")
{
    CHECK(!osmium::editor::loadDocument("/nonexistent/osmium/missing.txt", 4));
}
