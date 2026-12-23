#pragma once

// Replaces what a FolderSearch found, in all files (spec §10.6). Files that
// are open are changed in the editor, and are then unsaved; the others are
// changed on disk. It asks first.
//
// The latest replacement can be taken back, as long as the program runs,
// except in files that were changed since.

#include "editor/FileSession.h"
#include "editor/FolderSearch.h"
#include "project/FileReplace.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace osmium::editor {

class FolderReplace
{
public:
    struct Host
    {
        std::function<bool(const std::string& question)> ask; // blocks for the answer
        std::function<void()> done; // the files are others now
    };

    FolderReplace(Host host, FileSession& session);
    FolderReplace(const FolderReplace&) = delete; // jobs refer back to it
    FolderReplace& operator=(const FolderReplace&) = delete;

    // Replaces everything that's in the results.
    void replaceAll(const FolderSearch::Results& results, const std::string& replacement);
    bool canUndo() const
    {
        return !isRunning() && !undoable.empty();
    }
    void undo();
    // Some files may be done and others not: it's no time to quit.
    bool isRunning() const
    {
        return running;
    }

private:
    struct Item
    {
        std::filesystem::path path;
        std::vector<TextRange> matches; // to replace
        project::Replaced replaced;     // to undo
        // If it was open then: which file, and the version it became.
        uint64_t file = 0;
        uint64_t version = 0;
    };
    enum class Outcome
    {
        Done,
        Changed, // meanwhile: left alone
        OnDisk,  // it isn't open, so that's where to do it
    };

    void begin(bool undoing, std::vector<Item> items);
    void next();
    void finish();
    void count(Item&& item, bool isDone);
    FileSession::File* openFile(const std::filesystem::path& path) const;
    Outcome replaceInEditor(Item& item);
    Outcome undoInEditor(const Item& item);

    Host host;
    FileSession& session;
    project::Replacing what;
    std::vector<Item> undoable;

    bool running = false;
    bool isUndo = false;
    std::vector<Item> items; // to go through
    size_t position = 0;
    std::vector<Item> done;
    size_t changed = 0; // files that were, meanwhile
    size_t failed = 0;
    std::string firstError;
};

} // namespace osmium::editor
