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
// Other programs may change the files too (spec §10.6). The session keeps the
// text each file had on disk when it was last read or written. If something
// else is there now, it's taken over quietly, unless there are edits: then
// nothing is touched, and saving asks first. That's checked just before
// writing, so it holds even if nobody noticed the change until then.
//
// No window and no threads of its own: what it needs from outside comes
// through FileSession::Host, so tests can stand in for the worker pool and
// the user. Everything runs on the main thread, except the jobs.

#include "core/File.h"
#include "editor/Buffer.h"
#include "editor/FileProblems.h"
#include "editor/Highlighter.h"
#include "editor/PlaceMarks.h"
#include "editor/ServerText.h"
#include "editor/TextDiff.h"
#include "editor/TextRanges.h"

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
        // Asks whether to save a file although another program changed it,
        // which would be lost; otherwise as askUnsaved.
        std::function<bool(const std::filesystem::path&)> askOverwrite;
        // A file has been loaded, and needs a tab.
        std::function<void(uint64_t number)> opened;
        // This file is the one to look at now: it was opened (again), or
        // there's a question about it.
        std::function<void(uint64_t number)> show;
        // A file was written, by save() or saveAs().
        std::function<void(const std::filesystem::path&)> saved;
        // foldersToWatch() may be different now.
        std::function<void()> watch;
        // The files, their names or saved states, or message() changed.
        std::function<void()> changed;
    };

    // An open file. Its number is never used again for another one.
    struct File
    {
        uint64_t number;
        Buffer buffer;
        Highlighter highlighter{buffer};
        FileProblems problems{buffer};
        ServerText serverText{buffer};
        PlaceMarks places{buffer};
        TextRanges references{buffer}; // the ReferenceList's

        // What's on disk, as far as it's known: the buffer's text without the
        // edits since.
        struct OnDisk
        {
            buffer::Rope text;
            FileStamp stamp;
            std::filesystem::path realPath;
            uint64_t version = 0; // another one for each
            buffer::Encoding encoding = buffer::Encoding::Utf8;
        } onDisk;
        bool checking = false; // whether that's still so
        bool checkAgain = false;

        File(uint64_t fileNumber, const Document& document, size_t columns)
            : number(fileNumber), buffer(document, columns), onDisk{document.text, document.stamp, document.realPath, 0, document.encoding}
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

    // For the open files, and those opened later.
    void setTabWidth(size_t columns);
    void setInsertSpaces(bool on); // to indent those whose lines don't say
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
    enum class OpenAs
    {
        Usual,    // to be edited, even if it was read-only before
        ReadOnly, // unless it's open already
        AsItIs,   // the user goes to a place in it: if it's open, it stays what it is
    };
    // Opens a file, and shows it once it's loaded, or at once if it's open
    // already. If several are loading, the last one asked for is shown. Once
    // it is, `shown` is called with its number.
    void open(const std::filesystem::path& path, std::function<void(uint64_t number)> shown = {},
              OpenAs how = OpenAs::Usual);

    // Text that was never saved, from an Osmium that ended before it was.
    struct UnsavedText
    {
        std::string text;
        uint64_t diskHash = 0; // hashOf() what was on disk then
        std::optional<buffer::Encoding> encoding = std::nullopt; // to save it in, if it's known
    };
    struct ToOpen
    {
        std::filesystem::path path;
        std::function<Result<UnsavedText>()> readUnsaved; // on a worker; empty if there's none
        bool readOnly = false;
    };
    // Opens several files at once, without Host::opened or show. `done` gets
    // their numbers, in the same order, and has to see to it that each has a
    // tab. It's 0 for a file that couldn't be read. Unsaved text becomes an
    // edit, which can be undone.
    void openAll(std::vector<ToOpen> files, std::function<void(std::span<const uint64_t> numbers)> done);

    // Forgets what openAll() hasn't finished yet: `done` isn't called.
    void cancelOpenAll()
    {
        ++openAllRound;
    }
    bool isLoading() const // files for open()
    {
        return loading > 0;
    }

    // Saves a file's text as it is now (written shortly after).
    void save(uint64_t number);
    // Saves a file to a new path, which becomes its path. Refused if that
    // file is gone, or the path belongs to another open file.
    void saveAs(uint64_t number, const std::filesystem::path& path);

    // Has a file saved in another encoding from now on. If that would lose
    // something, it only says so. Checking that takes a moment.
    void changeEncoding(uint64_t number, buffer::Encoding encoding);

    // --- Changes on disk ---
    // The folders of the open files, and of what they link to.
    std::vector<std::filesystem::path> foldersToWatch() const;
    // Something changed in these folders: looks at the files in them.
    void foldersChanged(std::span<const std::filesystem::path> folders);
    // For renaming and deleting files, which may be open: runs the job when no
    // save is running, and starts none until what it returned has run. So a
    // save can't bring a file back at its old path.
    void changeOnDisk(Job job);
    // In such a job, a file or folder was renamed: open files follow.
    void renamed(const std::filesystem::path& from, const std::filesystem::path& to);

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
        bool overwrite = false; // whatever is there now
    };
    struct SaveResult
    {
        bool conflict = false; // another program changed the file: not written
        FileStamp stamp;
        std::filesystem::path realPath;
    };
    // What a look at a file on disk found.
    struct CheckResult
    {
        enum class Kind
        {
            Same,
            Gone,
            Changed,
            Unknown, // it can't be read just now
        };
        Kind kind = Kind::Unknown;
        FileStamp stamp;
        Document document;                // if it changed
        std::vector<Replacement> changes; // that lead there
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
    struct Loaded
    {
        Result<Document> document;
        std::optional<UnsavedText> unsaved;
        std::vector<Replacement> changes; // that lead to it
        bool diskChanged = false;         // since it was typed
        Loaded() : document(fail(ErrorCode::FileSystem, ""))
        {
        }
    };
    static Loaded loadWithUnsaved(const ToOpen& file, size_t columns);
    uint64_t addLoaded(const std::filesystem::path& path, const Loaded& loaded, size_t columns);
    void loadFinished(const std::filesystem::path& path, uint64_t load, const Result<Document>& loaded,
                      size_t columns, const std::function<void(uint64_t)>& shown, OpenAs how);
    bool refuses(const File& file); // to change it, as it's read-only; says so
    void queueSave(File& file, const std::filesystem::path& path);
    void writeNextSave();
    static Result<SaveResult> write(const SaveRequest& request, const std::optional<File::OnDisk>& expected);
    void saveFinished(const Result<SaveResult>& written);
    void saveConflicts(SaveRequest request);
    void dropDeparturesWith(uint64_t number); // they needed it saved
    void startNextChange();
    void check(File& file); // whether another program changed it
    static CheckResult look(const std::filesystem::path& path, const File::OnDisk& known, size_t columns);
    void checked(uint64_t number, uint64_t version, const CheckResult& found);
    void depart(Departure departure);
    void continueDepartures();
    Handled handleChanges(Departure& departure);

    Host host;
    size_t tabWidth;
    bool insertSpaces = true;

    std::vector<std::unique_ptr<File>> fileList;
    uint64_t lastNumber = 0;
    uint64_t latestLoad = 0;
    size_t loading = 0;
    uint64_t openAllRound = 0; // another one if those before it are cancelled
    std::optional<Message> currentMessage;
    bool saysLoading = false; // that's what the message is

    // Saves run one at a time, in the order asked for (two writers could
    // finish out of order). Each has its own snapshot, so later edits don't
    // change what it writes.
    std::deque<SaveRequest> saves; // the first is being written, unless `changing`
    std::deque<Job> changes;       // that wait for the saves
    bool changing = false;         // one is running
    std::vector<Departure> departures;
};

// A short name for each path: the file name, with its folder's name added
// where two would look the same.
std::vector<std::string> shortNames(std::span<const std::filesystem::path> paths);

} // namespace osmium::editor
