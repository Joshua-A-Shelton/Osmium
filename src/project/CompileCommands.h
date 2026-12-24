#pragma once

// Where a C or C++ project's compiler flags are (spec §8.1): in
// compile_commands.json, which the build system writes to its build folder.
// There may be several of those, one for each way of building.

#include <filesystem>
#include <vector>

namespace osmium::project {

struct CompileCommands
{
    // The folder with the one that was written last; empty if there's none.
    std::filesystem::path folder;
    // Where one may appear or change, for a FolderWatcher.
    std::vector<std::filesystem::path> toWatch;
    bool usesCMake = false; // so it's CMake that has to be told to write one
};

// Looks in the project's folder, in those in it, and further down in the ones
// that look like build folders. Takes a moment: for a worker.
CompileCommands findCompileCommands(const std::filesystem::path& project);

} // namespace osmium::project
