#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "project/FileList.h"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

using namespace osmium::project;

namespace {

struct Folder
{
    std::filesystem::path path = std::filesystem::temp_directory_path() / "osmium-file-list-test";

    Folder()
    {
        std::filesystem::remove_all(path);
        for (const char* folder : {".git", "src/app", "build/x", "Empty"})
        {
            std::filesystem::create_directories(path / folder);
        }
        for (const char* file : {".git/HEAD", "src/app/main.cpp", "src/b.cpp", "build/x/out.o", "a.txt", "notes.log"})
        {
            std::ofstream(path / file) << "x";
        }
        std::ofstream(path / ".gitignore") << "/build/\n*.log\n";
    }
    ~Folder()
    {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
    }
};

std::string all(const FileList& files)
{
    std::string out;
    for (size_t i = 0; i < files.size(); ++i)
    {
        out += (i == 0 ? "" : " ") + std::string(files[i]);
    }
    return out;
}

std::string all(const std::vector<FoundFile>& files)
{
    std::string out;
    for (const FoundFile& file : files)
    {
        out += (out.empty() ? "" : " ") + file.path;
    }
    return out;
}

FileList listOf(std::initializer_list<const char*> paths)
{
    FileList files;
    for (const char* path : paths)
    {
        files.add(path);
    }
    return files;
}

} // namespace

TEST_CASE("file list: every file but the ignored ones")
{
    Folder folder;
    std::atomic<bool> cancelled = false;
    CHECK(all(listFiles(folder.path, {}, cancelled)) == "src/app/main.cpp src/b.cpp .gitignore a.txt");

    SUBCASE("links")
    {
        // Windows allows links only to some users.
        std::error_code error;
        std::filesystem::create_directory_symlink(folder.path, folder.path / "src" / "round", error);
        if (!error)
        {
            std::filesystem::create_symlink(folder.path / "a.txt", folder.path / "c.txt", error);
            CHECK(all(listFiles(folder.path, {}, cancelled)) == "src/app/main.cpp src/b.cpp .gitignore a.txt c.txt");
        }
    }
    SUBCASE("no more than so many")
    {
        FileList files = listFiles(folder.path, {}, cancelled, 3);
        CHECK(files.size() == 3);
        CHECK(files.isCut);
        CHECK(!listFiles(folder.path, {}, cancelled, 4).isCut);
    }
    SUBCASE("cancelled, or not there")
    {
        CHECK(listFiles(folder.path / "nowhere", {}, cancelled).size() == 0);
        cancelled = true;
        CHECK(listFiles(folder.path, {}, cancelled).size() == 0);
    }
}

TEST_CASE("file list: a path as it's listed")
{
    std::filesystem::path folder = std::filesystem::temp_directory_path() / "x";
    CHECK(listedPath(folder / "src" / "a.cpp", folder) == "src/a.cpp");
    std::filesystem::path other = std::filesystem::temp_directory_path() / "xy" / "a.cpp";
    CHECK(std::filesystem::path(listedPath(other, folder)) == other);
    CHECK(std::filesystem::path(listedPath(other, {})) == other);
}

TEST_CASE("file list: the best matches first")
{
    FileList files = listOf({"main/other.txt", "src/domain.cpp", "src/main.cpp", "tests/mainTests.cpp", "z/main.cpp"});
    auto find = [&](std::string_view query, std::vector<std::string> recent = {}, size_t most = 100) {
        return findFiles(files, {}, recent, query, most);
    };
    // By name before by folder; of the names, those that begin with it.
    CHECK(all(find("main")) ==
          "src/main.cpp z/main.cpp tests/mainTests.cpp src/domain.cpp main/other.txt");
    CHECK(all(find("main", {}, 2)) == "src/main.cpp z/main.cpp");
    CHECK(all(find("main", {"z/main.cpp"})).starts_with("z/main.cpp src/main.cpp"));
    // Being recent doesn't make up for a worse match.
    CHECK(all(find("main", {"src/domain.cpp"})).starts_with("src/main.cpp"));
    CHECK(all(find("z/ma")) == "z/main.cpp");
    CHECK(find("xyz").empty());

    std::vector<FoundFile> found = find("main", {}, 1);
    CHECK(found[0].positions == std::vector<size_t>{4, 5, 6, 7}); // in the whole path
    CHECK(find("zmain")[0].positions == std::vector<size_t>{0, 2, 3, 4, 5});
}

TEST_CASE("file list: with nothing typed, the recent files and then the rest")
{
    Folder folder;
    FileList files = listOf({"src/b.cpp", "a.txt"});
    std::vector<std::string> recent = {"a.txt", "gone.txt", "notes.log"}; // the last is ignored, so not listed
    CHECK(all(findFiles(files, folder.path, recent, "", 100)) == "a.txt notes.log src/b.cpp");
    CHECK(all(findFiles(files, folder.path, recent, "", 1)) == "a.txt");
    CHECK(all(findFiles(files, folder.path, recent, "notes", 100)) == "notes.log");
    std::string whole = listedPath(folder.path / "a.txt", {});
    CHECK(all(findFiles({}, {}, std::vector{whole}, " ", 100)) == whole); // no folder is open
}
