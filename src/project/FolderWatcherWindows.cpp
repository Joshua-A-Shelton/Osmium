#include "core/File.h"
#include "core/Log.h"
#include "project/FolderChanges.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <cwctype>
#include <format>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>

namespace osmium::project {

namespace {

std::string reasonOf(DWORD error)
{
    return std::system_category().message(static_cast<int>(error));
}

// For comparing paths, as case doesn't matter.
std::wstring keyOf(const std::filesystem::path& path)
{
    std::wstring key = path.native();
    std::ranges::transform(key, key.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return key;
}

// While a folder is open, the ones it's in can't be renamed. So of the
// folders below the top one only that is opened, and the system reports what
// happens anywhere below it.
class DirectoryWatcher : public FolderWatcher
{
public:
    DirectoryWatcher(HANDLE completionPort, Callback changed)
        : port(completionPort), callback(std::move(changed)), thread([this] { run(); })
    {
    }

    ~DirectoryWatcher() override
    {
        {
            std::lock_guard lock(mutex);
            ending = true;
            for (const std::unique_ptr<Watch>& watch : watches)
            {
                end(*watch);
            }
        }
        PostQueuedCompletionStatus(port, 0, 0, nullptr); // wakes the thread
        thread.join();
        CloseHandle(port);
    }

    void setFolders(std::span<const std::filesystem::path> folders, const std::filesystem::path& top) override
    {
        std::lock_guard lock(mutex);
        std::wstring topKey = keyOf(top);
        std::wstring belowTop = topKey.ends_with(L'\\') ? topKey : topKey + L'\\';
        struct Needed
        {
            std::filesystem::path folder;
            std::wstring key;
            bool below;
        };
        std::vector<Needed> needed;
        wanted.clear();
        for (const std::filesystem::path& folder : folders)
        {
            std::wstring key = keyOf(folder);
            wanted.emplace(key, folder);
            bool inTop = !top.empty() && (key == topKey || key.starts_with(belowTop));
            const std::wstring& opened = inTop ? topKey : key;
            if (!std::ranges::contains(needed, opened, &Needed::key))
            {
                needed.push_back({inTop ? top : folder, opened, inTop});
            }
        }
        for (const std::unique_ptr<Watch>& watch : watches)
        {
            if (!watch->ended && std::ranges::none_of(needed, [&](const Needed& n) {
                    return n.key == watch->key && n.below == watch->below;
                }))
            {
                end(*watch);
            }
        }
        for (const Needed& each : needed)
        {
            if (std::ranges::none_of(watches, [&](const auto& w) {
                    return !w->ended && w->key == each.key && w->below == each.below;
                }))
            {
                begin(each.folder, each.key, each.below);
            }
        }
    }

private:
    struct Watch
    {
        OVERLAPPED overlapped = {}; // first: the system gives back a pointer to it
        HANDLE handle = INVALID_HANDLE_VALUE;
        std::filesystem::path folder;
        std::wstring key;
        bool below = false; // it's for the folders below it too
        bool ended = false; // the system has yet to let go of it
        DWORD buffer[64 * 1024 / sizeof(DWORD)]; // the most that works on network drives
    };

    void begin(const std::filesystem::path& folder, const std::wstring& key, bool below)
    {
        auto watch = std::make_unique<Watch>();
        watch->folder = folder;
        watch->key = key;
        watch->below = below;
        watch->handle = CreateFileW(folder.c_str(), FILE_LIST_DIRECTORY,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                    FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
        if (watch->handle == INVALID_HANDLE_VALUE)
        {
            DWORD error = GetLastError();
            if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)
            {
                warn(folder, error);
            }
            return;
        }
        if (!CreateIoCompletionPort(watch->handle, port, 1, 0) || !listen(*watch))
        {
            warn(folder, GetLastError());
            CloseHandle(watch->handle);
            return;
        }
        watches.push_back(std::move(watch));
    }

    void warn(const std::filesystem::path& folder, DWORD error)
    {
        if (!std::exchange(warned, true))
        {
            logWarning("couldn't watch '{}' for changes: {}", pathText(folder), reasonOf(error));
        }
    }

    // Asks for the next changes. The system keeps what happens until then.
    static bool listen(Watch& watch)
    {
        constexpr DWORD kinds = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                                FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE;
        return ReadDirectoryChangesW(watch.handle, watch.buffer, sizeof(watch.buffer), watch.below, kinds, nullptr,
                                     &watch.overlapped, nullptr) != 0;
    }

    // The system still has its buffer: it's destroyed when that comes back.
    static void end(Watch& watch)
    {
        if (!std::exchange(watch.ended, true))
        {
            CancelIoEx(watch.handle, &watch.overlapped);
        }
    }

    void run()
    {
        while (true)
        {
            FolderChanges changes;
            if (!handleNext(changes, INFINITE))
            {
                return;
            }
            // Those that come soon after belong to it.
            auto until = std::chrono::steady_clock::now() + collectTime;
            for (auto left = collectTime; left.count() > 0;
                 left = std::chrono::ceil<std::chrono::milliseconds>(until - std::chrono::steady_clock::now()))
            {
                if (!handleNext(changes, static_cast<DWORD>(left.count())))
                {
                    return;
                }
            }
            if (std::vector<FolderChange> all = changes.take(); !all.empty())
            {
                callback(std::move(all));
            }
        }
    }

    // False once the watcher ends and the system has let go of everything.
    bool handleNext(FolderChanges& changes, DWORD milliseconds)
    {
        DWORD size = 0;
        ULONG_PTR key = 0;
        OVERLAPPED* overlapped = nullptr;
        bool succeeded = GetQueuedCompletionStatus(port, &size, &key, &overlapped, milliseconds) != 0;
        std::lock_guard lock(mutex);
        if (overlapped)
        {
            auto found = std::ranges::find_if(watches, [&](const auto& w) { return &w->overlapped == overlapped; });
            Watch& watch = **found;
            if (!watch.ended)
            {
                if (succeeded)
                {
                    readChanges(watch, size, changes);
                }
                if (!succeeded || !listen(watch))
                {
                    addAllIn(watch, changes); // it's gone, probably
                    watch.ended = true;
                }
            }
            if (watch.ended)
            {
                CloseHandle(watch.handle);
                watches.erase(found);
            }
        }
        return !ending || !watches.empty();
    }

    void readChanges(const Watch& watch, DWORD size, FolderChanges& changes)
    {
        if (size == 0) // more than fits in the buffer: the system lost track
        {
            addAllIn(watch, changes);
            return;
        }
        for (auto at = reinterpret_cast<const std::byte*>(watch.buffer);;)
        {
            const auto& change = *reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(at);
            std::filesystem::path changed =
                watch.folder / std::wstring_view(change.FileName, change.FileNameLength / sizeof(wchar_t));
            auto folder = wanted.find(keyOf(changed.parent_path()));
            if (folder != wanted.end())
            {
                changes.add(folder->second, changed.filename(), change.Action != FILE_ACTION_MODIFIED);
            }
            if (change.NextEntryOffset == 0)
            {
                return;
            }
            at += change.NextEntryOffset;
        }
    }

    void addAllIn(const Watch& watch, FolderChanges& changes)
    {
        for (const auto& [key, folder] : wanted)
        {
            if (key == watch.key || (watch.below && key.starts_with(watch.key)))
            {
                changes.add(folder, {}, true);
            }
        }
    }

    const HANDLE port; // where the system reports what's done
    const Callback callback;
    std::mutex mutex; // for what follows
    std::vector<std::unique_ptr<Watch>> watches;
    std::map<std::wstring, std::filesystem::path> wanted; // the folders, by keyOf()
    bool warned = false;
    bool ending = false;
    std::thread thread; // last: it uses the rest
};

} // namespace

Result<std::unique_ptr<FolderWatcher>> FolderWatcher::create(Callback callback)
{
    HANDLE port = CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1);
    if (!port)
    {
        return fail(ErrorCode::FileSystem,
                    std::format("couldn't watch folders for changes: {}", reasonOf(GetLastError())));
    }
    return std::make_unique<DirectoryWatcher>(port, std::move(callback));
}

} // namespace osmium::project
