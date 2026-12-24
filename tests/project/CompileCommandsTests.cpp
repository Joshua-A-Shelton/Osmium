#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "project/CompileCommands.h"

#include <algorithm>
#include <chrono>
#include <fstream>

using namespace osmium::project;

TEST_CASE("compile commands: the latest, in the project or its build folders")
{
    std::filesystem::path folder = std::filesystem::temp_directory_path() / "osmium-flags-test";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    auto now = std::filesystem::file_time_type::clock::now();
    auto write = [&](const char* path, int age) {
        std::filesystem::create_directories((folder / path).parent_path());
        std::ofstream(folder / path) << "[]";
        std::filesystem::last_write_time(folder / path, now - std::chrono::minutes(age));
    };
    auto found = [&] { return findCompileCommands(folder).folder.lexically_relative(folder).generic_string(); };
    auto watches = [&](const char* path) {
        return std::ranges::contains(findCompileCommands(folder).toWatch, (folder / path).lexically_normal());
    };

    CHECK(findCompileCommands(folder).folder.empty());
    CHECK_FALSE(findCompileCommands(folder).usesCMake);
    CHECK(findCompileCommands(folder).toWatch == std::vector{folder}); // a build folder may appear
    write("CMakeLists.txt", 0);
    CHECK(findCompileCommands(folder).usesCMake);

    write("build/debug/compile_commands.json", 5);
    CHECK(found() == "build/debug");
    CHECK(watches("build"));
    CHECK(watches("build/debug"));
    write("compile_commands.json", 4);
    CHECK(found() == ".");
    write("anything/compile_commands.json", 3);
    CHECK(found() == "anything");
    write("out/build/x64-Debug/compile_commands.json", 2);
    CHECK(found() == "out/build/x64-Debug");
    write("cmake-build-debug/compile_commands.json", 1);
    CHECK(found() == "cmake-build-debug");
    // Not those of what the build got from elsewhere, or that are too deep.
    write("build/debug/CMakeCache.txt", 0);
    write("build/debug/_deps/x/compile_commands.json", 0);
    write("src/deep/compile_commands.json", 0);
    write(".hidden/compile_commands.json", 0);
    write("build/a/b/c/compile_commands.json", 0);
    CHECK(found() == "cmake-build-debug");
    CHECK(findCompileCommands(folder / "gone").folder.empty());
    std::filesystem::remove_all(folder);
}
