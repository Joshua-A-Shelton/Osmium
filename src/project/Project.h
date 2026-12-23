#pragma once

// The folder that's open, if there is one (spec §10.6). There's at most one
// at a time; opening another replaces it. What's in it is read in the
// background, a folder at a time as they're expanded, and again when they
// change.
//
// No window and no threads of its own: what it needs from outside comes
// through Project::Host, as with editor::FileSession. Everything runs on the
// main thread, except the jobs.

#include "project/FileTree.h"
#include "project/FolderWatcher.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace osmium::project {

class Project
{
public:
    // A job runs on another thread and returns what to do with its result,
    // which then runs on the main thread. Jobs may outlive the project; what
    // they return must not run after it's gone.
    using Job = std::function<std::function<void()>()>;

    struct Host
    {
        std::function<void(Job)> runInBackground;
        std::function<void()> changed; // anything there is to see
        std::function<void(const std::string& message)> failed;
        // foldersToWatch() may be different now. Called before they're read,
        // so that a change in between isn't missed.
        std::function<void()> watch;
        // The user's own list of what git ignores everywhere. It needn't exist.
        std::filesystem::path userIgnoreFile;
    };

    explicit Project(Host host);
    Project(const Project&) = delete; // jobs refer back to it
    Project& operator=(const Project&) = delete;

    void open(const std::filesystem::path& folder);
    FileTree* tree() const // null if no folder is open
    {
        return fileTree.get();
    }
    // --- Changes on disk ---
    std::vector<std::filesystem::path> foldersToWatch() const; // the expanded ones that can be seen
    // Something changed in these folders: reads those that matter again.
    void foldersChanged(std::span<const FolderChange> changes);

    // Another number whenever there's something new to see.
    uint64_t version() const
    {
        return currentVersion;
    }

    // --- The tree, which must be there ---
    // By its rows. Changes to it go through here, so that everyone who shows
    // it hears about them.
    void select(size_t row);
    void moveSelection(long rows);
    void expandSelected();   // if it is already: selects the first thing in it
    void collapseSelected(); // if it's a file, or collapsed: selects the folder it's in
    void toggle(size_t row); // expands or collapses a folder

private:
    void expand(FileTree::Node& node);
    void collapse(FileTree::Node& node);
    // Reads a folder, or does so again once it's done, if it's under way.
    // `rulesChanged`: what's ignored may be different, so what's expanded in
    // it is read too.
    void read(FileTree::Node& node, bool rulesChanged);
    void folderRead(const std::filesystem::path& path, uint64_t number, const Result<Contents>& contents);
    void notify();

    Host host;
    std::unique_ptr<FileTree> fileTree;
    uint64_t currentVersion = 0;
    uint64_t lastRead = 0; // job
};

} // namespace osmium::project
