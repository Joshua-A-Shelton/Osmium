#pragma once

// Which files git ignores (spec §10.6), by our own reading of .gitignore
// files. It gives the answers git does, but for files that are ignored and
// tracked all the same: git's index isn't read, so those count as ignored.
//
// What applies in a folder comes from several files: the .gitignore in it,
// those of the folders around it up to the repository's top, the
// repository's own .git/info/exclude, and the user's. The nearest one that
// says anything about a file decides.

#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace osmium::project {

// One ignore file's patterns.
class IgnoreFile
{
public:
    // Git goes by the file system: on Windows, case doesn't matter.
#if defined(_WIN32)
    static constexpr bool usualIgnoreCase = true;
#else
    static constexpr bool usualIgnoreCase = false;
#endif

    explicit IgnoreFile(std::string_view text, bool ignoreCase = usualIgnoreCase);

    // Whether it says a file is ignored, or with "!" that it isn't; nothing
    // if no pattern fits. `path` is the names of the folders the file is in,
    // starting from the ignore file's, and then its own.
    std::optional<bool> decide(std::span<const std::string> path, bool isFolder) const;
    bool empty() const
    {
        return patterns.empty();
    }

private:
    struct Pattern
    {
        std::vector<std::string> parts; // it was "a/b*/c": one for each name
        bool anywhere = false;          // without a slash: fits a name in any folder below
        bool onlyFolders = false;       // it ended in a slash
        bool negated = false;           // it started with "!"
    };
    bool fits(const Pattern& pattern, std::span<const std::string> path) const;

    std::vector<Pattern> patterns;
    bool ignoreCase;
};

// All that applies to what's in one folder. Never changed once it's made, and
// cheap to copy, also to another thread.
class Ignores
{
public:
    Ignores() = default; // outside any repository: nothing is ignored

    // For any folder; for one in a folder that this is for. Both read files,
    // so they're for a worker.
    static Ignores of(const std::filesystem::path& folder, const std::filesystem::path& userFile);
    Ignores inside(const std::filesystem::path& subfolder, bool isIgnored) const;

    // Whether a file or folder in the folder is ignored. A link counts as a
    // file, whatever it leads to.
    bool contains(const std::filesystem::path& name, bool isFolder) const;

private:
    struct Source
    {
        IgnoreFile file;
        size_t depth;                        // of its folder, below the repository's top
        std::shared_ptr<const Source> outer; // what's asked if this one has no answer
    };
    static Ignores ofRepository(const std::filesystem::path& top, const std::shared_ptr<const Source>& user);
    void add(const std::filesystem::path& file);

    std::shared_ptr<const Source> nearest;
    std::shared_ptr<const Source> user; // for repositories inside this one
    std::vector<std::string> folder;    // the names from the top to it
    bool inRepository = false;
    bool everything = false; // it's in an ignored folder
};

} // namespace osmium::project
