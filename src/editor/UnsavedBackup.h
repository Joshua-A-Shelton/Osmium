#pragma once

// Copies of unsaved text, for the case that Osmium ends before it's saved: a
// crash, a power cut, or the system shutting down (spec §10.7). They're
// written a moment after typing stops, in the background.
//
// They're in the state folder, where each running Osmium has a folder of its
// own with one file for each changed one, and holds a lock beside it. So a
// folder whose lock is free is left from one that ended. When Osmium quits as
// it should, its folder goes.
//
//   unsaved/<number>.lock
//   unsaved/<number>/<file>.text   a line of JSON about it, then the text
//
// Everything runs on the main thread, except the jobs.

#include "core/Error.h"
#include "core/FileLock.h"
#include "editor/FileSession.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace osmium::editor {

class UnsavedBackup
{
public:
    using Clock = std::chrono::steady_clock;
    // As FileSession's: it returns what to do on the main thread.
    using Job = std::function<std::function<void()>()>;

    struct Host
    {
        std::function<void(Job)> runInBackground;
        std::function<void(const std::string& message)> failed;
    };

    // `folder` is where all of them are; if it's empty, there are no copies.
    UnsavedBackup(Host host, std::filesystem::path folder);
    // Leaves the copies, unless discardAtEnd() was called. No job may be
    // running any more.
    ~UnsavedBackup();
    UnsavedBackup(const UnsavedBackup&) = delete; // jobs refer back to it
    UnsavedBackup& operator=(const UnsavedBackup&) = delete;

    // The folder that's open, or empty: the copies are found again when it's
    // opened the next time.
    void setProject(const std::filesystem::path& folder);
    // To be called after any change to these, which are all that are open.
    void update(std::span<const std::unique_ptr<FileSession::File>> files, Clock::time_point now);
    // When there's something to write; nothing if there isn't, or as long as a
    // job is running.
    std::optional<Clock::time_point> dueAt() const;
    // Writes what's due by now.
    void writeDue(std::span<const std::unique_ptr<FileSession::File>> files, Clock::time_point now);
    // Osmium is quitting as it should: nothing is unsaved any more.
    void discardAtEnd()
    {
        discard = true;
    }

    // --- What was left behind ---
    struct Copy
    {
        std::filesystem::path path; // of the copy
        std::filesystem::path file; // what it's of
    };
    // From one Osmium. As long as this is there, nobody else finds it.
    struct Leftover
    {
        std::filesystem::path folder; // that they're in
        std::filesystem::path lockPath;
        FileLock lock;
        std::filesystem::path project; // empty if no folder was open
        std::vector<Copy> copies;      // at least one
        std::filesystem::file_time_type written; // the last of them
    };
    static std::vector<Leftover> findLeftovers(const std::filesystem::path& folder);
    // Those of this project, the latest first. If two have the same file, only
    // the later one: the other stays where it is, for the next time.
    static std::vector<Leftover> ofProject(std::vector<Leftover> leftovers, const std::filesystem::path& project);
    static Result<FileSession::UnsavedText> read(const std::filesystem::path& copy); // for a worker
    static void remove(Leftover leftover);
    // Its text is open again: removes it once there are new copies.
    void replaces(Leftover leftover);

private:
    // What a copy is of. Another one calls for a new copy.
    struct Version
    {
        uint64_t text = 0;
        uint64_t onDisk = 0;
        std::filesystem::path path;
        std::filesystem::path project;
        buffer::Encoding encoding = buffer::Encoding::Utf8;
        bool operator==(const Version&) const = default;
    };
    struct Entry
    {
        std::optional<Version> wanted;  // nothing if there's to be no copy any more
        std::optional<Version> written; // or tried to
        Clock::time_point firstChange;  // since then
        Clock::time_point lastChange;
        size_t size = 0; // of the text
    };
    static Clock::time_point dueTime(const Entry& entry);
    bool makeOwnFolder();
    std::filesystem::path copyOf(uint64_t file) const;

    Host host;
    std::filesystem::path folder;
    std::filesystem::path project;
    // This Osmium's own, once there's something to write.
    std::filesystem::path ownFolder;
    std::optional<FileLock> ownLock;
    std::map<uint64_t, Entry> entries; // by the file's number
    std::vector<Leftover> replaced;
    bool writing = false;
    bool hasFailed = false; // said once
    bool discard = false;
};

} // namespace osmium::editor
