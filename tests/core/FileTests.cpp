#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "core/File.h"
#include "core/FileLock.h"

#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string_view>
#include <vector>
#include <string>
#include <system_error>

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

using osmium::readFile;
using osmium::Result;

namespace {

// The system's wording for an error, as readFile words it (lowercase).
std::string reason(std::errc error)
{
    std::string text = std::make_error_code(error).message();
    text[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(text[0])));
    return text;
}

bool endsWith(const std::string& text, const std::string& end)
{
    return text.size() >= end.size() && text.compare(text.size() - end.size(), end.size(), end) == 0;
}

std::filesystem::path scratch(const char* name)
{
    return std::filesystem::temp_directory_path() / name;
}

} // namespace

TEST_CASE("file: reads a whole file")
{
    std::filesystem::path path = scratch("osmium-file-test.txt");
    {
        std::ofstream file(path, std::ios::binary);
        file << "abc\n";
    }
    Result<std::vector<std::byte>> bytes = readFile(path);
    std::filesystem::remove(path);
    REQUIRE(bytes);
    CHECK(bytes->size() == 4);
}

TEST_CASE("file: a missing file says so")
{
    Result<std::vector<std::byte>> bytes = readFile("/nonexistent/osmium/missing.txt");
    REQUIRE(!bytes);
    CHECK(bytes.error().message.starts_with("couldn't open '"));
    CHECK(endsWith(bytes.error().message, ": " + reason(std::errc::no_such_file_or_directory)));
}

TEST_CASE("file: a folder says so")
{
    Result<std::vector<std::byte>> bytes = readFile(std::filesystem::temp_directory_path());
    REQUIRE(!bytes);
    CHECK(endsWith(bytes.error().message, ": " + reason(std::errc::is_a_directory)));
}

TEST_CASE("file: an unreadable file says why")
{
    std::filesystem::path path = scratch("osmium-file-locked.txt");
    {
        std::ofstream file(path, std::ios::binary);
        file << "secret";
    }
    std::filesystem::permissions(path, std::filesystem::perms::none);
    bool readable = static_cast<bool>(std::ifstream(path)); // as root (or on Windows), it still is
    Result<std::vector<std::byte>> bytes = readFile(path);
    std::filesystem::permissions(path, std::filesystem::perms::owner_all);
    std::filesystem::remove(path);
    if (readable)
    {
        MESSAGE("skipped: permissions don't stop this user reading the file");
        return;
    }
    REQUIRE(!bytes);
    CHECK(endsWith(bytes.error().message, ": " + reason(std::errc::permission_denied)));
}

namespace {

std::string readAll(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

// A fresh, empty folder for one test, removed when it ends.
struct ScratchFolder
{
    std::filesystem::path path;
    explicit ScratchFolder(const char* name) : path(scratch(name))
    {
        std::filesystem::remove_all(path);
        std::filesystem::create_directories(path);
    }
    ~ScratchFolder()
    {
        std::error_code ignored;
        std::filesystem::permissions(path, std::filesystem::perms::owner_all, ignored);
        std::filesystem::remove_all(path, ignored);
    }
    // Nothing left behind but these files.
    size_t entries() const
    {
        return static_cast<size_t>(
            std::distance(std::filesystem::directory_iterator(path), std::filesystem::directory_iterator()));
    }
};

std::vector<std::string_view> pieces(std::initializer_list<std::string_view> list)
{
    return std::vector<std::string_view>(list);
}

} // namespace

TEST_CASE("file: writing makes a new file, then replaces it")
{
    ScratchFolder folder("osmium-write-test");
    std::filesystem::path path = folder.path / "a.txt";
    REQUIRE(osmium::writeFile(path, pieces({"one ", "two"})));
    CHECK(readAll(path) == "one two");
    REQUIRE(osmium::writeFile(path, pieces({"three"})));
    CHECK(readAll(path) == "three");
    REQUIRE(osmium::writeFile(path, pieces({})));
    CHECK(readAll(path) == "");
    CHECK(folder.entries() == 1); // no temporary file left behind
}

TEST_CASE("file: names in any script")
{
    ScratchFolder folder("osmium-write-unicode-test");
    std::filesystem::path path = folder.path / u8"é日本😀.txt";
    CHECK(osmium::pathText(path.filename()) == "é日本😀.txt");
    REQUIRE(osmium::writeFile(path, pieces({"one"})));
    REQUIRE(osmium::writeFile(path, pieces({"two"})));
    CHECK(readAll(path) == "two");
    CHECK(folder.entries() == 1);
    std::filesystem::remove(path);
    Result<std::vector<std::byte>> bytes = readFile(path);
    REQUIRE(!bytes);
    CHECK(bytes.error().message.contains("é日本😀.txt"));
}

TEST_CASE("file: writing a folder fails without touching it")
{
    ScratchFolder folder("osmium-write-folder-test");
    osmium::Result<void> written = osmium::writeFile(folder.path, pieces({"x"}));
    REQUIRE(!written);
    CHECK(endsWith(written.error().message, ": " + reason(std::errc::is_a_directory)));
}

#if !defined(_WIN32)
namespace {
// A file's identity: a rename gives the name a new one, writing in place
// keeps it.
ino_t inode(const std::filesystem::path& path)
{
    struct stat info = {};
    stat(path.c_str(), &info);
    return info.st_ino;
}
} // namespace

TEST_CASE("file: a replaced file keeps its permissions")
{
    ScratchFolder folder("osmium-write-perms-test");
    std::filesystem::path path = folder.path / "private.txt";
    REQUIRE(osmium::writeFile(path, pieces({"old"})));
    using std::filesystem::perms;
    std::filesystem::permissions(path, perms::owner_read | perms::owner_write);
    ino_t before = inode(path);
    REQUIRE(osmium::writeFile(path, pieces({"new"})));
    CHECK(inode(path) != before); // replaced by a rename, not written in place
    CHECK(readAll(path) == "new");
    CHECK((std::filesystem::status(path).permissions() & perms::all) == (perms::owner_read | perms::owner_write));
}

TEST_CASE("file: a read-only file is refused and left alone")
{
    ScratchFolder folder("osmium-write-readonly-file-test");
    std::filesystem::path path = folder.path / "a.txt";
    REQUIRE(osmium::writeFile(path, pieces({"old"})));
    std::filesystem::permissions(path, std::filesystem::perms::owner_read);
    if (std::ofstream(path, std::ios::app)) // root can still write it
    {
        MESSAGE("skipped: permissions don't stop this user writing the file");
        return;
    }
    osmium::Result<void> written = osmium::writeFile(path, pieces({"new"}));
    REQUIRE(!written);
    CHECK(endsWith(written.error().message, ": the file is read-only"));
    CHECK(readAll(path) == "old");
    CHECK(folder.entries() == 1);
}

TEST_CASE("file: a symlink's target is written, and the link stays")
{
    ScratchFolder folder("osmium-write-link-test");
    std::filesystem::path target = folder.path / "target.txt";
    std::filesystem::path link = folder.path / "link.txt";
    REQUIRE(osmium::writeFile(target, pieces({"old"})));
    std::filesystem::create_symlink(target, link);
    REQUIRE(osmium::writeFile(link, pieces({"new"})));
    CHECK(std::filesystem::is_symlink(std::filesystem::symlink_status(link)));
    CHECK(readAll(target) == "new");
    CHECK(folder.entries() == 2);
}

TEST_CASE("file: a file with hard links is written in place, so every name sees the change")
{
    ScratchFolder folder("osmium-write-hardlink-test");
    std::filesystem::path first = folder.path / "first.txt";
    std::filesystem::path second = folder.path / "second.txt";
    REQUIRE(osmium::writeFile(first, pieces({"old"})));
    std::filesystem::create_hard_link(first, second);
    ino_t before = inode(first);
    REQUIRE(osmium::writeFile(first, pieces({"new"})));
    CHECK(inode(first) == before); // written in place
    CHECK(readAll(second) == "new");
    CHECK(std::filesystem::hard_link_count(first) == 2);
}

TEST_CASE("file: in a folder that takes no new files, an existing file is written in place")
{
    ScratchFolder folder("osmium-write-readonly-test");
    std::filesystem::path path = folder.path / "a.txt";
    REQUIRE(osmium::writeFile(path, pieces({"old"})));
    using std::filesystem::perms;
    std::filesystem::permissions(folder.path, perms::owner_read | perms::owner_exec);
    bool locked = !std::ofstream(folder.path / "probe"); // root can still write there
    if (!locked)
    {
        MESSAGE("skipped: permissions don't stop this user writing in the folder");
        return;
    }
    ino_t before = inode(path);
    REQUIRE(osmium::writeFile(path, pieces({"new"})));
    CHECK(readAll(path) == "new");
    CHECK(inode(path) == before); // written in place
    osmium::Result<void> created = osmium::writeFile(folder.path / "b.txt", pieces({"x"}));
    REQUIRE(!created);
    CHECK(created.error().message.starts_with("couldn't create '"));
    CHECK(endsWith(created.error().message, ": " + reason(std::errc::permission_denied)));
}
#endif

TEST_CASE("file: creating and renaming never overwrite")
{
    std::filesystem::path folder = std::filesystem::temp_directory_path() / "osmium-create-test";
    std::filesystem::remove_all(folder);
    CHECK(osmium::createFolder(folder));
    CHECK(osmium::createFolder(folder).error().message == "'osmium-create-test' already exists");
    CHECK(osmium::createFile(folder / "a"));
    CHECK(osmium::writeFile(folder / "a", std::vector<std::string_view>{"text"}));
    CHECK(osmium::createFile(folder / "a").error().message == "'a' already exists");
    CHECK(osmium::createFolder(folder / "a").error().message == "'a' already exists");
    CHECK(!osmium::createFile(folder / "none" / "a"));
    CHECK(osmium::createFile(folder / "b"));
    CHECK(osmium::renamePath(folder / "b", folder / "a").error().message == "'a' already exists");
    CHECK(std::filesystem::file_size(folder / "a") == 4);
    CHECK(osmium::renamePath(folder / "a", folder / "A")); // only the case
    CHECK(osmium::renamePath(folder / "A", folder / "c"));
    CHECK(std::filesystem::file_size(folder / "c") == 4);
    CHECK(!osmium::renamePath(folder / "a", folder / "d"));
    CHECK(osmium::deletePath(folder));
    CHECK(!std::filesystem::exists(folder));
}

TEST_CASE("file: whether a path is within a folder")
{
    CHECK(osmium::isWithin("/a/b/c", "/a/b"));
    CHECK(osmium::isWithin("/a/b", "/a/b"));
    CHECK(!osmium::isWithin("/a/bc", "/a/b"));
    CHECK(!osmium::isWithin("/a", "/a/b"));
}

TEST_CASE("a lock is held by one at a time, until it goes")
{
    std::filesystem::path path = std::filesystem::temp_directory_path() / "osmium-lock-test";
    {
        osmium::Result<std::optional<osmium::FileLock>> first = osmium::FileLock::take(path);
        REQUIRE(first);
        REQUIRE(first->has_value());
        osmium::Result<std::optional<osmium::FileLock>> second = osmium::FileLock::take(path);
        REQUIRE(second);
        CHECK(!second->has_value());
        osmium::FileLock moved = std::move(**first);
        first->reset();
        CHECK(!osmium::FileLock::take(path)->has_value());
    }
    CHECK(osmium::FileLock::take(path)->has_value());
    std::filesystem::remove(path);
    CHECK(!osmium::FileLock::take(path / "no" / "such" / "folder"));
}
