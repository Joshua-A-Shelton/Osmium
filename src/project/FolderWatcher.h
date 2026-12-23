#pragma once

// Tells when something changes in certain folders (spec §10.6): with inotify
// on Linux, and ReadDirectoryChangesW on Windows. It has one thread, which
// sleeps until the system reports something.
//
// It only says where to look again, not what happened exactly. What comes
// within a tenth of a second is reported together, so a program that writes
// a file in several steps, or many files, causes one report.
//
// Changes made by other computers on a network drive may not be noticed.

#include "core/Error.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <vector>

namespace osmium::project {

struct FolderChange
{
    std::filesystem::path folder;
    bool entries = false; // something in it was created, deleted or renamed, not just written to
    bool rules = false;   // what git ignores may have changed: its .gitignore, or .git
};

class FolderWatcher
{
public:
    // Called on the watcher's own thread, with each folder at most once.
    using Callback = std::function<void(std::vector<FolderChange>)>;

    static Result<std::unique_ptr<FolderWatcher>> create(Callback callback);
    virtual ~FolderWatcher() = default; // nothing is reported any more after it

    // Watches these folders, not what's in folders below them, and no others.
    // From when it returns, every change is noticed. Ones that can't be
    // watched, as they don't exist, are left out; asking again tries again.
    // `top` may be a folder that many of them are in.
    virtual void setFolders(std::span<const std::filesystem::path> folders, const std::filesystem::path& top) = 0;

protected:
    FolderWatcher() = default;
};

} // namespace osmium::project
