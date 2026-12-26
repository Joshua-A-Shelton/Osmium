#pragma once

// Replaces what a FolderSearch found, in all files (spec §10.6). Files that
// are open are changed in the editor, and are then unsaved; the others are
// changed on disk. It asks first. The latest replacement can be taken back: see
// FileChanges, which does the work.

#include "editor/FileChanges.h"
#include "editor/FileSession.h"
#include "editor/FolderSearch.h"
#include "editor/TextRanges.h"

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
        // As in FileChanges::Host.
        std::function<void(const std::filesystem::path& file, const std::vector<ReplacedText>& edits)>
            changedOnDisk = {};
    };

    FolderReplace(Host host, FileSession& session);

    // Replaces everything that's in the results.
    void replaceAll(const FolderSearch::Results& results, const std::string& replacement);
    bool canUndo() const
    {
        return changes.canUndo();
    }
    void undo()
    {
        changes.undo();
    }
    // Some files may be done and others not: it's no time to quit.
    bool isRunning() const
    {
        return changes.isRunning();
    }

private:
    void finished(const FileChanges::Outcome& outcome);

    Host host;
    FileSession& session;
    FileChanges changes;
};

} // namespace osmium::editor
