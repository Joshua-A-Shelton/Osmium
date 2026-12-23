// Moving files to the trash. On Linux with a trash of the test's own; on
// Windows there's only the user's, so that test runs when it's asked for:
// osmium_tests -tc="trash*" --no-skip

#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "core/File.h"
#include "project/Trash.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using namespace osmium::project;

namespace {

struct Fixture
{
    std::filesystem::path folder = std::filesystem::temp_directory_path() / "osmium-trash-test";

    Fixture()
    {
        std::filesystem::remove_all(folder);
        std::filesystem::create_directories(folder / "project" / "sub");
        write("project/a b.txt", "one");
        write("project/sub/c.txt", "c");
    }
    ~Fixture()
    {
        std::error_code ignored;
        std::filesystem::remove_all(folder, ignored);
    }
    void write(const char* name, const char* text) const
    {
        std::ofstream(folder / name) << text;
    }
    std::string read(const char* name) const
    {
        std::ifstream stream(folder / name);
        return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    }
    bool exists(const char* name) const
    {
        return std::filesystem::exists(std::filesystem::symlink_status(folder / name));
    }
};

} // namespace

#if defined(_WIN32)

TEST_CASE("trash: files and folders go to the Recycle Bin" * doctest::skip())
{
    Fixture f;
    auto trash = [&](const char* name) {
        osmium::Result<bool> moved = moveToTrash(f.folder / "project" / name);
        return !moved ? moved.error().message : *moved ? "moved" : "no trash";
    };
    // With TEMP on a network path (\\localhost\C$\...) there's none, and
    // nothing may happen.
    if (f.folder.native().starts_with(L"\\\\"))
    {
        CHECK(trash("a b.txt") == "no trash");
        CHECK(trash("sub") == "no trash");
        CHECK(f.read("project/a b.txt") == "one");
        CHECK(f.read("project/sub/c.txt") == "c");
        return;
    }
    CHECK(trash("a b.txt") == "moved");
    CHECK(!f.exists("project/a b.txt"));
    CHECK(trash("sub") == "moved");
    CHECK(!f.exists("project/sub"));
    CHECK(!moveToTrash(f.folder / "project" / "gone"));
}

#else

TEST_CASE("trash: files and folders go there, with where they were")
{
    Fixture f;
    const char* before = std::getenv("XDG_DATA_HOME");
    std::string old = before ? before : "";
    setenv("XDG_DATA_HOME", (f.folder / "data").c_str(), 1);

    CHECK(moveToTrash(f.folder / "project" / "a b.txt") == true);
    CHECK(!f.exists("project/a b.txt"));
    CHECK(f.read("data/Trash/files/a b.txt") == "one");
    std::string info = f.read("data/Trash/info/a b.txt.trashinfo");
    std::string place = std::filesystem::canonical(f.folder / "project").string();
    CHECK(info.starts_with("[Trash Info]\nPath=" + place + "/a%20b.txt\nDeletionDate=20"));
    CHECK(info.size() == std::string("[Trash Info]\nPath=\nDeletionDate=2026-12-22T10:00:00\n").size() + place.size() + 10);

    // Another of the same name, and one that's there without an info.
    f.write("project/a b.txt", "two");
    f.write("data/Trash/files/a b.2.txt", "stray");
    CHECK(moveToTrash(f.folder / "project" / "a b.txt") == true);
    CHECK(f.read("data/Trash/files/a b.3.txt") == "two");
    CHECK(f.read("data/Trash/files/a b.2.txt") == "stray");
    CHECK(!f.exists("data/Trash/info/a b.2.txt.trashinfo"));

    // A link to a folder goes itself, not what it leads to.
    std::filesystem::create_directory_symlink(f.folder / "project" / "sub", f.folder / "project" / "link");
    CHECK(moveToTrash(f.folder / "project" / "link") == true);
    CHECK(f.exists("project/sub/c.txt"));
    CHECK(moveToTrash(f.folder / "project" / "sub") == true);
    CHECK(f.read("data/Trash/files/sub/c.txt") == "c");

    // A name as long as they get.
    std::string longName(250, 'n');
    f.write(("project/" + longName).c_str(), "long");
    CHECK(moveToTrash(f.folder / "project" / longName) == true);

    CHECK(!moveToTrash(f.folder / "project" / "gone"));
    CHECK(!moveToTrash(f.folder / "data")); // the trash is in it
    CHECK(f.exists("data/Trash/files/sub/c.txt"));

    before ? setenv("XDG_DATA_HOME", old.c_str(), 1) : unsetenv("XDG_DATA_HOME");
}

#endif
