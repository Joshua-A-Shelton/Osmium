#pragma once

// What Osmium remembers (spec §10.7), in its state folder:
//
//   zoom.json                    Zoom.h
//   recent.json                  the folders, the latest first
//   folders/<name>-<hash>/       one for each of them:
//     session.json               SavedSession.h
//     lock                       held by the Osmium that has it open
//
// They're small, and read on the main thread. If the state
// folder can't be written, nothing is remembered, and that's all.

#include "core/Error.h"
#include "core/FileLock.h"
#include "editor/SavedSession.h"
#include "editor/Zoom.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace osmium::editor {

class SessionStore
{
public:
    // Older ones are forgotten, with their sessions.
    static constexpr size_t mostFolders = 30;

    // `stateFolder` may be empty (the system doesn't give one): then nothing
    // is remembered.
    explicit SessionStore(std::filesystem::path stateFolder);

    // --- Zoom ---
    Zoom zoom() const;
    void saveZoom(const Zoom& zoom);

    // --- Recent folders ---
    // As they're on disk now: another Osmium may have added some.
    std::vector<std::filesystem::path> recentFolders() const;
    void opened(const std::filesystem::path& folder); // makes it the latest
    void forget(const std::filesystem::path& folder);

    // --- A folder's session ---
    // Who has the lock may load and save it. Nothing if another Osmium does.
    // An error if there can't be one.
    Result<std::optional<FileLock>> lock(const std::filesystem::path& folder) const;
    // Nothing if there's none, or it can't be read.
    std::optional<SavedSession> load(const std::filesystem::path& folder) const;
    // What writes it, from any thread; empty if it's the same as the last
    // time. If a later one has written already, it does nothing.
    std::function<void()> save(const std::filesystem::path& folder, const SavedSession& session);

private:
    std::filesystem::path folderFor(const std::filesystem::path& folder) const;
    void writeRecent(std::vector<std::filesystem::path> folders);

    std::filesystem::path stateFolder;
    std::filesystem::path lastFolder; // that was saved
    std::string lastText;
    struct Writes
    {
        std::mutex mutex;
        uint64_t last = 0; // that has been done
    };
    std::shared_ptr<Writes> writes = std::make_shared<Writes>();
    uint64_t lastSave = 0;
};

// Makes a folder for what's only the user's, with those it's in: nobody else
// can look into it (on Windows, where the user's own folders are like that
// already, it's like any other).
Result<void> createPrivateFolder(const std::filesystem::path& path);

} // namespace osmium::editor
