#pragma once

// Changes places in many files at once, and takes that back: what Replace in
// Files (spec §10.6) and Rename (§8.1) have in common. Files that are open are
// changed in the editor, and are then unsaved; the others are changed on disk.
//
// The latest change can be taken back, as long as the program runs, except in
// files that were changed since.

#include "editor/FileSession.h"
#include "project/FileReplace.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace osmium::editor {

class FileChanges
{
public:
    struct Item
    {
        std::filesystem::path path;
        std::vector<TextRange> places; // to replace, in order
    };
    // Replaces them in a text. Nothing if it isn't what it was any more. Called on
    // any thread.
    using Change =
        std::function<std::optional<project::NewText>(std::string_view text, std::span<const TextRange> places)>;

    struct Outcome
    {
        bool isUndo = false;
        size_t places = 0; // that were changed, or changed back
        size_t files = 0;
        size_t changed = 0; // files that were, meanwhile: they're left alone
        size_t failed = 0;
        std::string firstError;
    };
    struct Host
    {
        // After some files, if there are many.
        std::function<void(bool isUndo, size_t files, size_t ofFiles)> progress;
        std::function<void(const Outcome& outcome)> done;
        // A file that isn't open was. May be null.
        std::function<void(const std::filesystem::path& file, const std::vector<ReplacedText>& edits)>
            changedOnDisk = {};
    };

    FileChanges(Host host, FileSession& session);
    FileChanges(const FileChanges&) = delete; // jobs refer back to it
    FileChanges& operator=(const FileChanges&) = delete;

    // Not while it's running. If all files are open, it's done at once.
    void start(std::vector<Item> items, Change change);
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
    struct Changed
    {
        Item item;
        project::Replaced replaced = {}; // to undo
        // If it was open then: which file, and the version it became.
        uint64_t file = 0;
        uint64_t version = 0;
    };
    enum class Result
    {
        Done,
        Changed, // meanwhile: left alone
        OnDisk,  // it isn't open, so that's where to do it
    };

    void begin(bool undoing, std::vector<Changed> wanted);
    void next();
    void finish();
    void count(Changed&& file, bool isDone);
    Result changeInEditor(Changed& file);
    Result undoInEditor(const Changed& file);

    Host host;
    FileSession& session;
    Change change;
    std::vector<Changed> undoable;

    bool running = false;
    std::vector<Changed> files; // to go through
    size_t position = 0;
    std::vector<Changed> done;
    Outcome outcome;
};

// What to add to a message if not all files were changed, or "".
std::string whatWasLeft(const FileChanges::Outcome& outcome);

// "1 file", "2 files".
std::string counted(size_t count, std::string_view one, std::string_view several);

// The open file with this path; null if there's none.
FileSession::File* openFileAt(const FileSession& session, const std::filesystem::path& path);

} // namespace osmium::editor
