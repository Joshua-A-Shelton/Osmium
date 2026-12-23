#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "project/FileReplace.h"
#include "project/FileSearch.h"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>

using namespace osmium;
using namespace osmium::project;

namespace {

const std::atomic<bool> never = false;

// "1:text@offset,offset" for each line.
std::string show(const FileMatches& found)
{
    std::string out;
    for (size_t i = 0; i < found.lines.size(); ++i)
    {
        out += (i == 0 ? "" : " | ") + std::to_string(found.lines[i].number) + ":" + std::string(found.textOf(i));
        for (uint64_t match : found.matchesOf(i))
        {
            out += "@" + std::to_string(match);
        }
    }
    return out;
}

struct Folder
{
    std::filesystem::path path = std::filesystem::temp_directory_path() / "osmium-file-search-test";
    Folder()
    {
        std::filesystem::remove_all(path);
        std::filesystem::create_directories(path);
    }
    ~Folder()
    {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
    }
    std::filesystem::path write(const char* name, std::string_view text) const
    {
        std::ofstream(path / name, std::ios::binary) << text;
        return path / name;
    }
    static std::string read(const std::filesystem::path& file)
    {
        std::ifstream stream(file, std::ios::binary);
        return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
    }
};

} // namespace

TEST_CASE("file search: the lines with matches")
{
    CHECK(show(findInText("one\r\n  two one one\n\none", {.text = "one"}, never)) ==
          "0:one@0 | 1:two one one@11@15 | 3:one@20");
    CHECK(show(findInText("one", {.text = "two"}, never)) == "");
    CHECK(show(findInText("a  b", {.text = "  "}, never)) == "0:a  b@1");
    CHECK(show(findInText("   b", {.text = "  "}, never)) == "0:   b@0"); // the blanks are the match
}

TEST_CASE("file search: only a part of a long line")
{
    std::string line = "ä";
    for (int i = 0; i < 1000; ++i)
    {
        line += "é";
    }
    std::string text = line + "X" + line + "\nX";
    FileMatches found = findInText(text, {.text = "X", .matchCase = true}, never);
    REQUIRE(found.lines.size() == 2);
    CHECK(found.lines[0].isCut);
    CHECK(!found.lines[1].isCut);
    std::string_view shown = found.textOf(0);
    CHECK(shown.size() <= 300);
    CHECK(shown.starts_with("é"));
    CHECK(shown.ends_with("é"));
    CHECK(shown[found.matches[0] - found.lines[0].offset] == 'X');
}

TEST_CASE("file search: files that aren't text, or can't be read")
{
    Folder folder;
    CHECK(show(searchFile(folder.write("a", "x one"), {.text = "one"}, never).found) == "0:x one@2");
    SearchedFile binary = searchFile(folder.write("b", std::string_view("one\0one", 7)), {.text = "one"}, never);
    CHECK(binary.found.lines.empty());
    CHECK(!binary.isMissed);
    CHECK(searchFile(folder.path / "missing", {.text = "one"}, never).isMissed);
    CHECK(searchFile(folder.path, {.text = "one"}, never).isMissed);
}

TEST_CASE("file replace: some of the matches, and back")
{
    Replacing what = {{.text = "one"}, "three"};
    std::string text = "One two one\r\nONE";
    uint64_t offsets[] = {0, 13};
    std::optional<NewText> changed = replaceMatches(text, what, offsets);
    REQUIRE(changed);
    CHECK(changed->text == "three two one\r\nthree");
    CHECK(restoreMatches(changed->text, what, changed->replaced) == text);
    CHECK(!restoreMatches(changed->text + " ", what, changed->replaced));
    uint64_t wrong[] = {0, 12};
    CHECK(!replaceMatches(text, what, wrong));
    what.replacement = "";
    changed = replaceMatches(text, what, offsets);
    REQUIRE(changed);
    CHECK(changed->text == " two one\r\n");
    CHECK(restoreMatches(changed->text, what, changed->replaced) == text);
}

TEST_CASE("file replace: on disk")
{
    Folder folder;
    std::filesystem::path file = folder.write("a", "a b a");
    Replacing what = {{.text = "a"}, "xx"};
    uint64_t offsets[] = {0, 4};
    Result<std::optional<Replaced>> replaced = replaceInFile(file, what, offsets);
    REQUIRE(replaced);
    REQUIRE(*replaced);
    CHECK(Folder::read(file) == "xx b xx");
    CHECK(restoreFile(file, what, **replaced) == true);
    CHECK(Folder::read(file) == "a b a");
    CHECK(restoreFile(file, what, **replaced) == false); // it's not what was written
    folder.write("a", "- a b a");
    replaced = replaceInFile(file, what, offsets);
    REQUIRE(replaced);
    CHECK(!*replaced);
    CHECK(Folder::read(file) == "- a b a");
    CHECK(!replaceInFile(folder.path / "missing", what, offsets));
}

TEST_CASE("file replace: in a UTF-16 file, which stays one")
{
    using namespace std::string_view_literals;
    Folder folder;
    std::string_view before = "\xFF\xFE\x92\x21" "a\0b\0\n\0a\0"sv;
    std::filesystem::path file = folder.write("wide", before);
    Replacing what{.query = {.text = "a"}, .replacement = "\xC3\xA9"};
    SearchedFile searched = searchFile(file, what.query, never);
    CHECK(show(searched.found) == "0:\xE2\x86\x92" "ab@3 | 1:a@6"); // offsets are the UTF-8 text's
    Result<std::optional<Replaced>> replaced = replaceInFile(file, what, searched.found.matches);
    REQUIRE(replaced);
    REQUIRE(*replaced);
    CHECK(Folder::read(file) == "\xFF\xFE\x92\x21\xE9\0b\0\n\0\xE9\0"sv);
    Result<bool> restored = restoreFile(file, what, **replaced);
    REQUIRE(restored);
    CHECK(*restored);
    CHECK(Folder::read(file) == before);
}
