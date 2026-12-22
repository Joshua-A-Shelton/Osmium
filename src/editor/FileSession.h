#pragma once

// The open files, and everything that reads, writes or closes them:
// opening, saving, and asking about unsaved changes before one goes away.
// Which tabs show them is the Workspace's.
//
// Files are read and written in the background while editing goes on, so
// opening, saving, closing and quitting overlap. Nothing here relies on a
// check made earlier: a save's text is fixed when it's asked for, and
// unsaved changes are checked at the moment a file would go away.
//
// No window and no threads of its own: what it needs from outside comes
// through FileSession::Host, so tests can stand in for the worker pool and
// the user. Everything runs on the main thread, except the jobs.

#include "editor/Buffer.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace osmium::editor {

enum class UnsavedChoice
{
    Save,
    Discard,
    Cancel,
};

class FileSession
{
public:
    // A job runs on another thread and returns what to do with its result,
    // which then runs on the main thread. Jobs may outlive the session;
    // what they return must not run after it's gone.
    using Job = std::function<std::function<void()>()>;

    struct Host
    {
        std::function<void(Job)> runInBackground;
        // Asks whether to save the changes to this file; blocks for the
        // answer. `show` was called for it, so the user can see it.
        std::function<UnsavedChoice(const std::filesystem::path&)> askUnsaved;
        // A file has been loaded, and needs a tab.
        std::function<void(uint64_t number)> opened;
        // This file is the one to look at now: it was opened (again), or
        // there's a question about it.
        std::function<void(uint64_t number)> show;
        // A file was written, by save() or saveAs().
        std::function<void(const std::filesystem::path&)> saved;
        // The files, their names or saved states, or message() changed.
        std::function<void()> changed;
    };

    // An open file. Its number is never used again for another one.
    struct File
    {
        uint64_t number;
        Buffer buffer;

        File(uint64_t fileNumber, const Document& document, size_t columns)
            : number(fileNumber), buffer(document, columns)
        {
        }
    };

    // Something to tell the user, until the next command.
    struct Message
    {
        std::string text;
        bool isError = false;
    };

    FileSession(Host host, size_t tabWidth);

    void setTabWidth(size_t columns); // of the open files, and those opened later
    FileSession(const FileSession&) = delete; // jobs refer back to it
    FileSession& operator=(const FileSession&) = delete;

    // --- The open files ---
    // In the order they were opened.
    std::span<const std::unique_ptr<File>> files() const
    {
        return fileList;
    }
    File* find(uint64_t number) const; // null if it isn't open

    const std::optional<Message>& message() const
    {
        return currentMessage;
    }
    void showMessage(std::string text, bool isError = false);
    void clearMessage(); // doesn't call Host::changed

    // --- Opening, saving, closing ---
    // Opens a file, and shows it once it's loaded, or at once if it's open
    // already. If several are loading, the last one asked for is shown.
    void open(const std::filesystem::path& path);

    // Saves a file's text as it is now (written shortly after).
    void save(uint64_t number);
    // Saves a file to a new path, which becomes its path. Refused if that
    // file is gone, or the path belongs to another open file.
    void saveAs(uint64_t number, const std::filesystem::path& path);

    // Calls `proceed` once running saves of a file are done and its changes
    // are saved or discarded: it can be closed then. Not at all if the
    // question is cancelled or a save fails. Asked again while the first
    // waits, the later `proceed` replaces the earlier.
    void whenHandled(uint64_t number, std::function<void()> proceed);
    // The same for several files, asking about each in turn. `which` lists
    // them, and is asked again after every wait, as they may have changed by
    // then. `key` tells a repeated request from another one; it mustn't be a
    // file's number.
    void whenHandled(uint64_t key, std::function<std::vector<uint64_t>()> which, std::function<void()> proceed);
    // The same for every file, asking about each in turn (to quit). The
    // files stay open: cancelling leaves everything as it was.
    void whenAllHandled(std::function<void()> proceed);
    // Closes a file, without asking. Nothing may refer to it any more.
    void close(uint64_t number);

private:
    struct SaveRequest
    {
        Buffer::SaveSnapshot snapshot;
        uint64_t number; // the file it's of
    };
    // A close or quit, waiting for its files' changes to be handled.
    struct Departure
    {
        uint64_t key; // the file, 0 for all of them, or the caller's for several
        std::function<std::vector<uint64_t>()> which;
        std::function<void()> proceed;
        // Versions of files the user chose not to save. Another edit makes
        // another version, which is asked about again.
        std::vector<std::pair<uint64_t, uint64_t>> discarded;
    };
    enum class Handled
    {
        Yes,
        Waiting, // for saves
        Cancelled,
    };

    File* findByPath(const std::filesystem::path& path) const; // open, or being saved there
    const SaveRequest* lastSaveOf(uint64_t number) const;
    void loadFinished(const std::filesystem::path& path, uint64_t load, const Result<Document>& loaded,
                      size_t columns);
    void queueSave(File& file, const std::filesystem::path& path);
    void writeNextSave();
    void saveFinished(const Result<void>& written);
    void depart(Departure departure);
    void continueDepartures();
    Handled handleChanges(Departure& departure);

    Host host;
    size_t tabWidth;

    std::vector<std::unique_ptr<File>> fileList;
    uint64_t lastNumber = 0;
    uint64_t latestLoad = 0;
    std::optional<Message> currentMessage;

    // Saves run one at a time, in the order asked for (two writers could
    // finish out of order). Each has its own snapshot, so later edits don't
    // change what it writes.
    std::deque<SaveRequest> saves; // the first is being written
    std::vector<Departure> departures;
};

// A short name for each path: the file name, with its folder's name added
// where two would look the same.
std::vector<std::string> shortNames(std::span<const std::filesystem::path> paths);

} // namespace osmium::editor
