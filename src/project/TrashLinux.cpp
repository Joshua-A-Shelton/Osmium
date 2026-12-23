// The freedesktop.org Trash specification, version 1.0.
//
// A trash folder has two folders in it: what's thrown away goes to "files",
// and "info" says for each thing where it was and when it was deleted, in a
// file with the same name and ".trashinfo". There's one trash in the home
// folder. Other drives have their own, at their top, so that nothing needs
// copying.

#include "core/File.h"
#include "project/Trash.h"

#include <fcntl.h>
#include <mntent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <format>
#include <optional>
#include <string>
#include <system_error>

namespace osmium::project {

namespace {

struct TrashFolder
{
    std::filesystem::path path;
    std::filesystem::path top; // of its drive; empty for the one in the home folder
};

std::unexpected<Error> failure(const std::filesystem::path& path, int error)
{
    return fail(ErrorCode::FileSystem, std::format("couldn't move '{}' to the trash: {}", pathText(path),
                                                   std::generic_category().message(error)));
}

// A folder that only the user may look into, as others' trash is private.
bool makePrivateFolder(const std::filesystem::path& path)
{
    struct stat status;
    return (mkdir(path.c_str(), 0700) == 0 || errno == EEXIST) && lstat(path.c_str(), &status) == 0 &&
           S_ISDIR(status.st_mode) && status.st_uid == getuid();
}

std::optional<dev_t> deviceOf(const std::filesystem::path& path)
{
    struct stat status;
    return lstat(path.c_str(), &status) == 0 ? std::optional(status.st_dev) : std::nullopt;
}

// $XDG_DATA_HOME/Trash, made if need be. Empty if it can't be.
std::filesystem::path homeTrash()
{
    const char* data = std::getenv("XDG_DATA_HOME");
    std::filesystem::path base = data ? data : "";
    if (!base.is_absolute()) // the standard says to ignore it then
    {
        const char* home = std::getenv("HOME");
        base = home ? std::filesystem::path(home) / ".local" / "share" : std::filesystem::path();
    }
    if (!base.is_absolute())
    {
        return {};
    }
    std::error_code error;
    std::filesystem::create_directories(base, error);
    // Unlike the others, this one may be a link: it's the user's own doing.
    std::filesystem::path trash = base / "Trash";
    if (mkdir(trash.c_str(), 0700) != 0 && !std::filesystem::is_directory(trash, error))
    {
        return {};
    }
    return std::filesystem::canonical(trash, error);
}

bool isMountPoint(const std::filesystem::path& path)
{
    std::FILE* mounts = setmntent("/proc/self/mounts", "r");
    if (!mounts)
    {
        return false;
    }
    bool found = false;
    mntent entry;
    char buffer[8192];
    while (!found && getmntent_r(mounts, &entry, buffer, sizeof(buffer)))
    {
        found = path == entry.mnt_dir;
    }
    endmntent(mounts);
    return found;
}

// The one to use for what's in this folder, whose path has no links.
std::optional<TrashFolder> trashFor(const std::filesystem::path& folder)
{
    std::optional<dev_t> device = deviceOf(folder);
    std::filesystem::path home = homeTrash();
    if (!home.empty() && device == deviceOf(home))
    {
        return TrashFolder{home, {}};
    }
    std::filesystem::path top = folder;
    while (top.has_relative_path() && deviceOf(top.parent_path()) == device)
    {
        top = top.parent_path();
    }
    // A btrfs subvolume looks like a drive of its own, but isn't one: file
    // managers wouldn't look for a trash there.
    if (!device || !isMountPoint(top))
    {
        return std::nullopt;
    }
    // An administrator can make one folder for everybody's. The sticky bit
    // keeps users from deleting each other's.
    std::string user = std::to_string(getuid());
    struct stat shared;
    if (lstat((top / ".Trash").c_str(), &shared) == 0 && S_ISDIR(shared.st_mode) && (shared.st_mode & S_ISVTX) != 0 &&
        makePrivateFolder(top / ".Trash" / user))
    {
        return TrashFolder{top / ".Trash" / user, top};
    }
    std::filesystem::path own = top / (".Trash-" + user);
    return makePrivateFolder(own) ? std::optional(TrashFolder{own, top}) : std::nullopt;
}

// As in a URL, but with its slashes left as they are.
std::string percentEncoded(const std::string& text)
{
    std::string out;
    for (char c : text)
    {
        bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                     std::string_view("/-_.~").contains(c);
        out += plain ? std::string(1, c) : std::format("%{:02X}", static_cast<unsigned char>(c));
    }
    return out;
}

std::string infoFor(const std::filesystem::path& place, const TrashFolder& trash)
{
    std::filesystem::path shown = trash.top.empty() ? place : place.lexically_relative(trash.top);
    std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm local = {};
    localtime_r(&now, &local);
    char date[32];
    std::strftime(date, sizeof(date), "%Y-%m-%dT%H:%M:%S", &local);
    return std::format("[Trash Info]\nPath={}\nDeletionDate={}\n", percentEncoded(shown.native()), date);
}

// Its name in the trash: the same, or if that's taken (try 2 and up) with a
// number.
std::string trashedName(const std::filesystem::path& name, int attempt)
{
    std::string stem = name.stem().native();
    std::string extension = name.extension().native();
    // Room for ".trashinfo" and the number, in the 255 bytes there are.
    constexpr size_t most = 230;
    if (stem.size() + extension.size() > most)
    {
        stem = (stem + extension).substr(0, most);
        extension.clear();
    }
    return attempt == 1 ? stem + extension : std::format("{}.{}{}", stem, attempt, extension);
}

} // namespace

Result<bool> moveToTrash(const std::filesystem::path& path)
{
    std::error_code error;
    std::filesystem::path folder = std::filesystem::canonical(path.parent_path(), error);
    if (error)
    {
        return failure(path, error.value());
    }
    std::filesystem::path place = folder / path.filename();
    std::optional<dev_t> device = deviceOf(place);
    if (!device)
    {
        return failure(path, errno);
    }
    if (device != deviceOf(folder))
    {
        return false; // a drive is mounted there: that can't be moved
    }
    std::optional<TrashFolder> trash = trashFor(folder);
    if (!trash || !makePrivateFolder(trash->path / "files") || !makePrivateFolder(trash->path / "info"))
    {
        return false;
    }
    if (isWithin(trash->path, place) || isWithin(place, trash->path))
    {
        return fail(ErrorCode::FileSystem, std::format("couldn't move '{}' to the trash: the trash is there", pathText(path)));
    }

    std::string info = infoFor(place, *trash);
    for (int attempt = 1;; ++attempt)
    {
        // The info comes first: making it takes the name, for all programs
        // that do this.
        std::string name = trashedName(path.filename(), attempt);
        std::filesystem::path infoPath = trash->path / "info" / (name + ".trashinfo");
        int file = open(infoPath.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (file < 0)
        {
            if (errno == EEXIST)
            {
                continue;
            }
            return failure(path, errno);
        }
        ssize_t written = write(file, info.data(), info.size());
        int problem = written < 0 ? errno : written != static_cast<ssize_t>(info.size()) ? ENOSPC : 0;
        problem = close(file) != 0 && problem == 0 ? errno : problem;
        std::filesystem::path target = trash->path / "files" / name;
        if (problem == 0)
        {
            if (renameat2(AT_FDCWD, place.c_str(), AT_FDCWD, target.c_str(), RENAME_NOREPLACE) == 0)
            {
                return true;
            }
            problem = errno;
            struct stat status;
            if (problem == EINVAL && lstat(target.c_str(), &status) != 0) // see renamePath()
            {
                if (rename(place.c_str(), target.c_str()) == 0)
                {
                    return true;
                }
                problem = errno;
            }
        }
        unlink(infoPath.c_str());
        if (problem == EXDEV)
        {
            return false;
        }
        if (problem != EEXIST) // left there without an info
        {
            return failure(path, problem);
        }
    }
}

} // namespace osmium::project
