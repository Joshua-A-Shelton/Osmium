#pragma once

// The open files, and everything that reads, writes or closes them:
// opening, saving, switching between them, and asking about unsaved changes
// before one goes away.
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
        // answer. The file is the active one, so the user can see it.
        std::function<UnsavedChoice(const std::filesystem::path&)> askUnsaved;
        // Another file is active, or none. The old one may be gone already.
        std::function<void()> activeChanged;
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
    // In the order of their tabs.
    std::span<const std::unique_ptr<File>> files() const
    {
        return fileList;
    }
    // The file being edited, or null and 0 if none is open.
    Buffer* activeBuffer() const;
    uint64_t activeNumber() const
    {
        return active;
    }
    void activate(uint64_t number);
    // Goes through the files by how recently they were active (Ctrl+Tab):
    // forward to older ones, or back. The order stays as it was until
    // finishSwitch() (Ctrl released), so repeating goes further back.
    void switchRecent(bool forward);
    void finishSwitch();

    const std::optional<Message>& message() const
    {
        return currentMessage;
    }
    void showMessage(std::string text, bool isError = false);
    void clearMessage(); // doesn't call Host::changed

    // --- Opening, saving, closing ---
    // Opens a file in a new tab, active once it's loaded. If it's open
    // already, just makes it active. If several are loading, the last one
    // asked for ends up active.
    void open(const std::filesystem::path& path);

    // Saves the active file's text as it is now (written shortly after).
    void save();
    // Saves a file to a new path, which becomes its path. Refused if that
    // file is gone, or the path belongs to another open file.
    void saveAs(uint64_t number, const std::filesystem::path& path);

    // Closes a file, once running saves are done and its changes are saved
    // or discarded. Not at all if the question is cancelled or a save fails.
    void close(uint64_t number);
    // The same for every file, asking about each in turn, then `proceed`
    // (quit). The files stay open: cancelling leaves everything as it was.
    void whenAllHandled(std::function<void()> proceed);

private:
    struct SaveRequest
    {
        Buffer::SaveSnapshot snapshot;
        uint64_t number; // the file it's of
    };
    // A close or quit, waiting for its files' changes to be handled.
    struct Departure
    {
        uint64_t number; // the file, or 0 for all of them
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

    File* find(uint64_t number) const;
    File* findByPath(const std::filesystem::path& path) const; // open, or being saved there
    const SaveRequest* lastSaveOf(uint64_t number) const;
    void setActive(uint64_t number); // without touching the recent order
    void remove(uint64_t number);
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
    uint64_t active = 0;
    std::vector<uint64_t> recent; // every file, most recently active first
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
