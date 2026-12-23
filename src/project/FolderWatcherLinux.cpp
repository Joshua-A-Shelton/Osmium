#include "core/File.h"
#include "core/Log.h"
#include "project/FolderChanges.h"

#include <poll.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <format>
#include <mutex>
#include <system_error>
#include <thread>

namespace osmium::project {

namespace {

constexpr uint32_t entryEvents = IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO;
// The folder itself is gone from its path. The watch would follow it.
constexpr uint32_t goneEvents = IN_DELETE_SELF | IN_MOVE_SELF | IN_IGNORED | IN_UNMOUNT;
constexpr uint32_t watchedEvents = entryEvents | IN_MODIFY | IN_CLOSE_WRITE | IN_DELETE_SELF | IN_MOVE_SELF | IN_ONLYDIR;

class InotifyWatcher : public FolderWatcher
{
public:
    InotifyWatcher(int inotifyHandle, int stopHandle, Callback changed)
        : inotify(inotifyHandle), stop(stopHandle), callback(std::move(changed)), thread([this] { run(); })
    {
    }

    ~InotifyWatcher() override
    {
        uint64_t one = 1;
        [[maybe_unused]] ssize_t written = write(stop, &one, sizeof(one)); // wakes the thread
        thread.join();
        close(inotify);
        close(stop);
    }

    void setFolders(std::span<const std::filesystem::path> folders, const std::filesystem::path&) override
    {
        std::lock_guard lock(mutex);
        // The new ones first: if two paths lead to one folder, its watch
        // isn't ended in between.
        std::vector<Watch> old = std::exchange(watches, {});
        for (const std::filesystem::path& folder : folders)
        {
            if (std::ranges::contains(watches, folder, &Watch::folder))
            {
                continue;
            }
            auto known = std::ranges::find(old, folder, &Watch::folder);
            if (known != old.end())
            {
                watches.push_back(*known);
                continue;
            }
            // Two paths to one folder get the same number.
            int number = inotify_add_watch(inotify, folder.c_str(), watchedEvents);
            if (number >= 0)
            {
                watches.push_back({number, folder});
            }
            else if (errno != ENOENT && errno != ENOTDIR && !std::exchange(warned, true))
            {
                logWarning("couldn't watch '{}' for changes: {}", pathText(folder),
                           std::generic_category().message(errno));
            }
        }
        for (const Watch& gone : old)
        {
            if (!std::ranges::contains(watches, gone.number, &Watch::number))
            {
                inotify_rm_watch(inotify, gone.number);
            }
        }
    }

private:
    struct Watch
    {
        int number; // the system's
        std::filesystem::path folder;
    };

    // Waits until the watcher ends (true), or for this long or until there's
    // something to read.
    bool ended(int milliseconds, bool untilEvents)
    {
        pollfd handles[] = {{stop, POLLIN, 0}, {inotify, POLLIN, 0}};
        while (poll(handles, untilEvents ? 2 : 1, milliseconds) < 0 && errno == EINTR)
        {
        }
        return handles[0].revents != 0;
    }

    void run()
    {
        while (!ended(-1, true) && !ended(static_cast<int>(collectTime.count()), false))
        {
            FolderChanges changes;
            readEvents(changes);
            if (std::vector<FolderChange> all = changes.take(); !all.empty())
            {
                callback(std::move(all));
            }
        }
    }

    void readEvents(FolderChanges& changes)
    {
        alignas(inotify_event) char buffer[16 * 1024];
        std::lock_guard lock(mutex);
        while (true)
        {
            ssize_t size = read(inotify, buffer, sizeof(buffer)); // doesn't wait
            if (size <= 0)
            {
                return;
            }
            for (ssize_t at = 0; at < size;)
            {
                inotify_event event; // the system's own layout: a name follows it
                std::memcpy(&event, buffer + at, sizeof(event));
                handle(event, event.len > 0 ? buffer + at + sizeof(event) : "", changes);
                at += static_cast<ssize_t>(sizeof(event) + event.len);
            }
        }
    }

    void handle(const inotify_event& event, const char* name, FolderChanges& changes)
    {
        bool lostTrack = (event.mask & IN_Q_OVERFLOW) != 0; // of every folder
        bool gone = (event.mask & goneEvents) != 0;
        for (const Watch& watch : watches)
        {
            if (lostTrack || watch.number == event.wd)
            {
                changes.add(watch.folder, name, lostTrack || gone || (event.mask & entryEvents) != 0);
            }
        }
        if (gone && std::erase_if(watches, [&](const Watch& w) { return w.number == event.wd; }) > 0 &&
            (event.mask & IN_MOVE_SELF) != 0)
        {
            inotify_rm_watch(inotify, event.wd); // it still exists elsewhere
        }
    }

    const int inotify;
    const int stop;
    const Callback callback;
    std::mutex mutex; // for `watches` and what the system has of them
    std::vector<Watch> watches;
    bool warned = false; // once is enough: it's mostly the same reason for all
    std::thread thread;  // last: it uses the rest
};

} // namespace

Result<std::unique_ptr<FolderWatcher>> FolderWatcher::create(Callback callback)
{
    int inotify = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    int stop = eventfd(0, EFD_CLOEXEC);
    if (inotify < 0 || stop < 0)
    {
        std::string reason = std::generic_category().message(errno);
        close(inotify);
        close(stop);
        return fail(ErrorCode::FileSystem, std::format("couldn't watch folders for changes: {}", reason));
    }
    return std::make_unique<InotifyWatcher>(inotify, stop, std::move(callback));
}

} // namespace osmium::project
