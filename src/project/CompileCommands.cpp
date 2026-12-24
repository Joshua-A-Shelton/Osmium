#include "project/CompileCommands.h"

#include "core/File.h"

#include <algorithm>
#include <optional>
#include <string>
#include <system_error>

namespace osmium::project {

namespace {

constexpr int deepest = 3; // folders below the project's: "out/build/x64-Debug"
constexpr size_t mostFolders = 1000; // that are looked at

class Search
{
public:
    CompileCommands found;

    void look(const std::filesystem::path& folder, int depth, bool isBuildFolder)
    {
        std::error_code error;
        std::filesystem::path file = folder / "compile_commands.json";
        std::filesystem::file_time_type written = std::filesystem::last_write_time(file, error);
        if (!error && (!latest || written > *latest))
        {
            latest = written;
            found.folder = folder;
        }
        bool isConfigured = std::filesystem::exists(folder / "CMakeCache.txt", error);
        if (depth == 0 || isBuildFolder || isConfigured)
        {
            found.toWatch.push_back(folder);
        }
        // What's in a configured one are parts of the build. Further down only
        // folders for builds are of interest.
        if (depth == deepest || (depth > 0 && (isConfigured || !isBuildFolder)))
        {
            return;
        }
        std::filesystem::directory_iterator it(folder, std::filesystem::directory_options::skip_permission_denied, error);
        for (; !error && it != std::filesystem::directory_iterator(); it.increment(error))
        {
            std::string name = pathText(it->path().filename());
            std::error_code unknown;
            if (name.starts_with('.') || name == "CMakeFiles" || !it->is_directory(unknown) ||
                it->is_symlink(unknown) || ++count > mostFolders)
            {
                continue;
            }
            look(it->path(), depth + 1,
                 isBuildFolder || name.starts_with("build") || name.starts_with("cmake-build") || name == "out");
        }
    }

private:
    std::optional<std::filesystem::file_time_type> latest;
    size_t count = 0;
};

} // namespace

CompileCommands findCompileCommands(const std::filesystem::path& project)
{
    Search search;
    std::error_code ignored;
    search.found.usesCMake = std::filesystem::exists(project / "CMakeLists.txt", ignored);
    search.look(project, 0, false);
    return std::move(search.found);
}

} // namespace osmium::project
