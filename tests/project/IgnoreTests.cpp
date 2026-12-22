// .gitignore patterns. What's expected is what git itself says (`git
// check-ignore --no-index`).

#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "project/Ignore.h"

#include <chrono>
#include <string>
#include <string_view>
#include <vector>

using namespace osmium::project;

namespace {

// "yes", "no" (by a "!"), or "-". A path that ends in a slash is a folder's.
std::string decide(std::string_view file, std::string_view path, bool ignoreCase = false)
{
    bool isFolder = path.ends_with('/');
    std::vector<std::string> names(1);
    for (char c : path.substr(0, path.size() - (isFolder ? 1 : 0)))
    {
        c == '/' ? void(names.emplace_back()) : names.back().push_back(c);
    }
    std::optional<bool> decided = IgnoreFile(file, ignoreCase).decide(names, isFolder);
    return !decided ? "-" : *decided ? "yes" : "no";
}

} // namespace

TEST_CASE("ignore: without a slash a pattern fits at any depth, with one only from the top")
{
    CHECK(decide("*.o", "a.o") == "yes");
    CHECK(decide("*.o", "x/y/a.o") == "yes");
    CHECK(decide("*.o", "a.oo") == "-");
    CHECK(decide("/a", "a") == "yes");
    CHECK(decide("/a", "x/a") == "-");
    CHECK(decide("x/a", "x/a") == "yes");
    CHECK(decide("x/a", "y/x/a") == "-");
    CHECK(decide("x/*", "x/a") == "yes");
    CHECK(decide("x/*", "x/y/a") == "-");
}

TEST_CASE("ignore: a slash at the end is for folders only")
{
    CHECK(decide("build/", "build/") == "yes");
    CHECK(decide("build/", "build") == "-");
    CHECK(decide("build/", "x/build/") == "yes"); // it doesn't count as a slash
}

TEST_CASE("ignore: two stars are for any number of folders")
{
    CHECK(decide("**/a", "a") == "yes");
    CHECK(decide("**/a", "x/y/a") == "yes");
    CHECK(decide("x/**", "x/y/a") == "yes");
    CHECK(decide("x/**", "x/") == "-");
    CHECK(decide("x/**/a", "x/a") == "yes");
    CHECK(decide("x/**/a", "x/y/z/a") == "yes");
    CHECK(decide("x/**/a", "x/y/z/b") == "-");
    CHECK(decide("**/x/**/a", "x/b/x/c/a") == "yes");
    CHECK(decide("/x**", "xyz") == "yes"); // not on their own: like one
    CHECK(decide("/x**", "x/y") == "-");
}

TEST_CASE("ignore: the last pattern that fits decides")
{
    CHECK(decide("*.o\n!a.o", "a.o") == "no");
    CHECK(decide("*.o\n!a.o", "b.o") == "yes");
    CHECK(decide("!a.o\n*.o", "a.o") == "yes");
}

TEST_CASE("ignore: wildcards and sets")
{
    CHECK(decide("a?c", "abc") == "yes");
    CHECK(decide("a?c", "ac") == "-");
    CHECK(decide("a*b*c", "aXbXbXc") == "yes");
    CHECK(decide("[a-c]x", "bx") == "yes");
    CHECK(decide("[!a-c]x", "bx") == "-");
    CHECK(decide("[^a-c]x", "dx") == "yes");
    CHECK(decide("[]a]", "]") == "yes");
    CHECK(decide("[a-]", "-") == "yes");
    CHECK(decide("[[:digit:]_]", "7") == "yes");
    CHECK(decide("[[:digit:]_]", "_") == "yes");
    CHECK(decide("[[:nonsense:]_]", "_") == "-");
    CHECK(decide("[a", "[a") == "-"); // malformed
    CHECK(decide("*.[oa]", "x/lib.a") == "yes");
    CHECK(decide("ABC[x-z]", "abcY", true) == "yes");
    CHECK(decide("ABC", "abc") == "-");
}

TEST_CASE("ignore: how the lines are read")
{
    CHECK(decide("# a\n\n\nb", "a") == "-");
    CHECK(decide("#a", "#a") == "-");
    CHECK(decide("\\#a", "#a") == "yes");
    CHECK(decide("\\!a", "!a") == "yes");
    CHECK(decide("a\r\nb\r\n", "a") == "yes");
    CHECK(decide("a   ", "a") == "yes");
    CHECK(decide("a\\ ", "a ") == "yes");
    CHECK(decide("a b", "a b") == "yes");
    CHECK(decide("\xEF\xBB\xBFx", "x") == "yes");
    CHECK(decide("a\\", "a") == "-");
    CHECK(decide("a\\*", "a*") == "yes");
    CHECK(decide("a\\*", "ab") == "-");
    for (std::string_view nothing : {"", "/", "!", "//", "\n\n", "\\", "[", "!/"})
    {
        CHECK(decide(nothing, "a") == "-");
    }
}

TEST_CASE("ignore: many stars don't take forever")
{
    auto start = std::chrono::steady_clock::now();
    std::string pattern;
    std::string folders;
    for (int i = 0; i < 30; ++i)
    {
        pattern += "a*";
        folders += "**/a/";
    }
    CHECK(decide(pattern + "b", std::string(200, 'a')) == "-");
    std::string path;
    for (int i = 0; i < 100; ++i)
    {
        path += "a/";
    }
    CHECK(decide(folders + "b", path + "c") == "-");
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(1));
}
