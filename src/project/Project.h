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
#include <optional>
#include <span>
#include <string>
#include <string_view>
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
        // As runInBackground, for creating, renaming and deleting: these must
        // not run at the same time as a save.
        std::function<void(Job)> changeOnDisk;
        // It has been done, on disk. What was renamed or deleted may be a
        // folder, with open files in it.
        std::function<void(const std::filesystem::path& file)> created; // not for a folder
        std::function<void(const std::filesystem::path& from, const std::filesystem::path& to)> renamed;
        std::function<void(const std::filesystem::path& path, bool forGood)> deleted;
        // Asks whether to delete it for good, as there's no trash for it;
        // blocks for the answer.
        std::function<bool(const std::filesystem::path& path)> askDelete;
        // The user's own list of what git ignores everywhere. It needn't exist.
        std::filesystem::path userIgnoreFile;
    };

    explicit Project(Host host);
    Project(const Project&) = delete; // jobs refer back to it
    Project& operator=(const Project&) = delete;

    // `expanded`: folders in it to expand as they appear.
    void open(const std::filesystem::path& folder, std::vector<std::filesystem::path> expanded = {});
    FileTree* tree() const // null if no folder is open
    {
        return fileTree.get();
    }

    // --- Changes on disk ---
    std::vector<std::filesystem::path> expandedFolders() const; // in the open one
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

    // --- Creating, renaming, deleting ---
    // A row to type a name into: see FileTree. A new one goes in the selected
    // folder, or the one the selected file is in.
    void nameNew(bool isFolder);
    void renameSelected(); // not the topmost folder
    void stopNaming();     // without doing anything
    // The name has been typed: does it on disk. If that's not possible, the
    // row stays as it is, to try another name.
    void finishNaming(const std::string& name);
    // The same, but the user has gone on to something else: the row is as
    // usual again whatever comes of it, and a new file isn't opened.
    void leaveNaming(const std::string& name);
    // Moves it to the system's trash. Not the topmost folder.
    void trashSelected();

private:
    void expand(FileTree::Node& node);
    void collapse(FileTree::Node& node);
    // Reads a folder, or does so again once it's done, if it's under way.
    // `rulesChanged`: what's ignored may be different, so what's expanded in
    // it is read too.
    void read(FileTree::Node& node, bool rulesChanged);
    void folderRead(const std::filesystem::path& path, uint64_t number, const Result<Contents>& contents);
    // The same, but what's being read of it now doesn't count: that may be
    // from before a change of ours.
    void readAnew(const std::filesystem::path& folder);
    bool isNewName(const std::string& name) const; // for what's being named
    // Creates or renames it. `left`: see leaveNaming.
    void changeName(const std::string& name, bool left);
    void nameTaken(uint64_t number, const std::filesystem::path& from, const std::filesystem::path& to);
    void notify();

    Host host;
    std::unique_ptr<FileTree> fileTree;
    std::vector<std::filesystem::path> toExpand; // once they're there
    uint64_t currentVersion = 0;
    uint64_t lastRead = 0; // job
    uint64_t lastNaming = 0; // another number whenever one starts or ends
    bool finishing = false;  // its change on disk is under way
    std::filesystem::path revealIn; // once this folder is read: what's selected
};

// What's wrong with a name for a file or folder, for people; nothing if it's
// fine. Windows allows less, and takes some names for something else.
#if defined(_WIN32)
constexpr bool onWindows = true;
#else
constexpr bool onWindows = false;
#endif
std::optional<std::string> nameProblem(std::string_view name, bool forWindows = onWindows);

} // namespace osmium::project
