#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "buffer/TextSearch.h"
#include "core/Characters.h"
#include "core/Utf8.h"

#include <atomic>
#include <string>

using namespace osmium::buffer;

namespace {

// Where the matches start: "0 4".
std::string find(std::string_view text, SearchQuery query, TextRange range = {0, 1'000'000'000})
{
    std::atomic<bool> cancelled = false;
    std::string out;
    for (const TextRange& match : findAll(Rope(text), query, range, cancelled).matches)
    {
        CHECK((query.isRegex || match.end - match.start == query.text.size()));
        out += (out.empty() ? "" : " ") + std::to_string(match.start);
    }
    return out;
}

} // namespace

TEST_CASE("search: matches in order, without overlaps")
{
    CHECK(find("one two one", {.text = "one"}) == "0 8");
    CHECK(find("aaaaa", {.text = "aa"}) == "0 2");
    CHECK(find("one", {.text = "one two"}) == "");
    CHECK(find("one", {.text = ""}) == "");
    CHECK(find("", {.text = "a"}) == "");
}

TEST_CASE("search: upper and lower case")
{
    CHECK(find("Save save SAVE", {.text = "sAve"}) == "0 5 10");
    CHECK(find("Save save SAVE", {.text = "save", .matchCase = true}) == "5");
    CHECK(find("Über ÜBER über", {.text = "über"}) == "0 6 12");
    CHECK(find("ЖУК жук ΣΟΦΟΣ σοφος", {.text = "Жук"}) == "0 7");
    CHECK(find("ΣΟΦΟΣ σοφος", {.text = "σοφοσ"}) == "0 11"); // both small sigmas
    CHECK(find("ĞğĹĺŽžẤấ", {.text = "ğĹžẤ"}) == "");
    CHECK(find("ĞĺŽấ", {.text = "ğĹžẤ"}) == "0");
    for (char32_t c = 1; c < 0x3000; ++c)
    {
        std::string before;
        std::string after;
        osmium::appendUtf8(before, c);
        osmium::appendUtf8(after, osmium::foldCase(c));
        REQUIRE(before.size() == after.size()); // the search relies on it
        REQUIRE(osmium::foldCase(osmium::foldCase(c)) == osmium::foldCase(c));
    }
}

TEST_CASE("search: whole words")
{
    CHECK(find("cat concat cats cat_ cat", {.text = "cat", .wholeWords = true}) == "0 21");
    CHECK(find("écat caté (cat)", {.text = "cat", .wholeWords = true}) == "13");
    CHECK(find("a->b a->bc", {.text = "->b", .wholeWords = true}) == "1");
    CHECK(find("aaa aa", {.text = "aa", .wholeWords = true}) == "4");
}

TEST_CASE("search: within a range, and no more than so many")
{
    CHECK(find("one one one", {.text = "one"}, {1, 7}) == "4");
    CHECK(find("one one one", {.text = "one"}, {4, 6}) == ""); // only a part of it is in there
    CHECK(find("cats", {.text = "cat", .wholeWords = true}, {0, 3}) == ""); // the word goes on after it
    std::atomic<bool> cancelled = false;
    SearchResult result = findAll(Rope("aaaa"), {.text = "a"}, {0, 4}, cancelled, 3);
    CHECK(result.matches.size() == 3);
    CHECK(result.isCut);
    CHECK(!findAll(Rope("aaa"), {.text = "a"}, {0, 3}, cancelled, 3).isCut);
    cancelled = true;
    CHECK(findAll(Rope("aaaa"), {.text = "a"}, {0, 4}, cancelled).matches.empty());
}

TEST_CASE("search: a large text, across the blocks it's read in")
{
    // Every match is where it should be, wherever a block ends.
    std::string text;
    std::string expected;
    while (text.size() < 1'500'000)
    {
        expected += (expected.empty() ? "" : " ") + std::to_string(text.size());
        text += "Nädel";
        text.append(1 + text.size() % 97, text.size() % 2 == 0 ? '.' : ' ');
    }
    CHECK(find(text, {.text = "nÄdel"}) == expected);
    CHECK(find(text, {.text = "Nädel", .matchCase = true, .wholeWords = true}) == expected);
    std::string far(600'000, 'x');
    CHECK(find(far + "yz", {.text = far.substr(0, 300'000)}) == "0 300000"); // longer than a block
}

TEST_CASE("search: patterns")
{
    CHECK(find("one two  one", {.text = "o\\w* ", .isRegex = true}) == "0 6");
    CHECK(find("One ONE", {.text = "one", .isRegex = true}) == "0 4");
    CHECK(find("One ONE", {.text = "O[a-z]e", .matchCase = true, .isRegex = true}) == "0");
    CHECK(find("cat cats", {.text = "ca|cat", .wholeWords = true, .isRegex = true}) == "0");
    CHECK(find("aXbX", {.text = "X?", .isRegex = true}) == "0 1 3"); // not again right after a match
    CHECK(find("ab\nab", {.text = "$", .isRegex = true}) == "2 5");
    CHECK(find("aaa", {.text = "a+", .isRegex = true}, {1, 2}) == "1");
    CHECK(find("cats", {.text = "cat\\b", .isRegex = true}, {0, 3}) == ""); // what's after it counts
    CHECK(find("aa", {.text = "^a", .isRegex = true}, {1, 2}) == "");
    CHECK(find("a", {.text = "a(", .isRegex = true}) == "");
    QueryCheck check;
    CHECK(check.problem({.text = "a("}) == "");
    CHECK(check.problem({.text = "a(", .isRegex = true}) == "a ( isn't closed");
    CHECK(check.problem({.text = "a()", .isRegex = true}) == "");
}

TEST_CASE("search: a pattern in a large text, whose matches are longer than the blocks")
{
    std::string text = std::string(700'000, 'x') + "<" + std::string(600'000, 'y') + ">" + std::string(300'000, 'x') + "<>";
    std::atomic<bool> cancelled = false;
    SearchResult result = findAll(Rope(text), {.text = "<[^>]*>", .isRegex = true}, {0, text.size()}, cancelled);
    REQUIRE(result.matches.size() == 2);
    CHECK(result.matches[0] == TextRange{700'000, 1'300'002});
    CHECK(result.matches == findAll(std::string_view(text), {.text = "<[^>]*>", .isRegex = true}, cancelled).matches);
    cancelled = true;
    CHECK(findAll(Rope(text), {.text = "x", .isRegex = true}, {0, text.size()}, cancelled).matches.empty());
}

TEST_CASE("replacing: what the replacement can have of the match")
{
    auto replace = [](std::string_view text, SearchQuery query, std::string_view replacement) {
        std::atomic<bool> never = false;
        std::vector<TextRange> matches = findAll(text, query, never).matches;
        REQUIRE(matches.size() == 1);
        std::string made = Replacer(query, replacement).textFor(text, matches[0]);
        CHECK(made == Replacer(query, replacement).textFor(Rope(text), matches[0]));
        return made;
    };
    SearchQuery query = {.text = "(?<key>\\w+)=(\\d)?(\\w)", .isRegex = true};
    CHECK(replace("- ab=7c;", query, "$3$2 $1") == "c7 ab");
    CHECK(replace("- ab=7c;", query, "[$0] ${key} ${1}0") == "[ab=7c] ab ab0");
    CHECK(replace("- ab=c;", query, "<$2>") == "<>"); // it wasn't there
    CHECK(replace("- ab=c;", query, "$$1 $9 $13 ${no} ${ $ \\\\n\\n\\t\\d") == "$1 $9 ab3 ${no} ${ $ \\n\n\t\\d");
    CHECK(replace("cats", {.text = "cat"}, "$0\\n") == "$0\\n"); // it's not a pattern
    CHECK(replace("xab", {.text = "\\Bb|(\\w)(?:b)", .isRegex = true}, "$1") == "a");
}
