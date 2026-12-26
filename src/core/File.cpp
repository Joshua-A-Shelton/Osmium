#include "core/File.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <format>
#include <fstream>
#include <optional>
#include <system_error>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <io.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace osmium {

namespace {

// The system's explanation, worded to follow a colon: "no such file or
// directory". (Messages come capitalized, and on Windows end in ".\r\n".)
std::string describe(std::error_code error)
{
    std::string text = error.message();
    while (!text.empty() && (text.back() == '.' || std::isspace(static_cast<unsigned char>(text.back()))))
    {
        text.pop_back();
    }
    if (!text.empty())
    {
        text[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(text[0])));
    }
    return text;
}

// Why `path` couldn't be opened or read. Streams don't say, so ask the file
// system first (it answers reliably for a missing file or a folder), then
// fall back on errno as the failed call left it.
std::string reasonFor(const std::filesystem::path& path, int failedErrno)
{
    std::error_code error;
    std::filesystem::file_status status = std::filesystem::status(path, error);
    if (status.type() == std::filesystem::file_type::not_found)
    {
        return describe(std::make_error_code(std::errc::no_such_file_or_directory)); // the same words on every system
    }
    if (error)
    {
        return describe(error);
    }
    if (std::filesystem::is_directory(status))
    {
        return describe(std::make_error_code(std::errc::is_a_directory));
    }
    if (failedErrno != 0)
    {
        return describe(std::error_code(failedErrno, std::generic_category()));
    }
    return {};
}

Error fileError(std::string_view what, const std::filesystem::path& path, int failedErrno)
{
    std::string reason = reasonFor(path, failedErrno);
    std::string message = reason.empty() ? std::format("couldn't {} '{}'", what, pathText(path))
                                         : std::format("couldn't {} '{}': {}", what, pathText(path), reason);
    return Error{ErrorCode::FileSystem, std::move(message)};
}

Error writeError(std::string_view what, const std::filesystem::path& path, std::error_code error)
{
    return Error{ErrorCode::FileSystem, std::format("couldn't {} '{}': {}", what, pathText(path), describe(error))};
}

Error writeError(std::string_view what, const std::filesystem::path& path, int failedErrno)
{
    if (failedErrno == 0)
    {
        return Error{ErrorCode::FileSystem, std::format("couldn't {} '{}'", what, pathText(path))};
    }
    return writeError(what, path, std::error_code(failedErrno, std::generic_category()));
}

// A FILE* that closes itself.
struct OpenFile
{
    std::FILE* file = nullptr;
    ~OpenFile()
    {
        if (file)
        {
            std::fclose(file);
        }
    }
    // Closes now, reporting failure (fclose can report a delayed write error).
    // Even a failed fclose ends the FILE*, so closing again does nothing.
    bool close()
    {
        if (!file)
        {
            return true;
        }
        int result = std::fclose(file);
        file = nullptr;
        return result == 0;
    }
};

// "x": fail if the file exists (for making a new temporary file).
std::FILE* openForWriting(const std::filesystem::path& path, bool mustBeNew)
{
#if defined(_WIN32)
    return _wfopen(path.c_str(), mustBeNew ? L"wbx" : L"wb");
#else
    return std::fopen(path.c_str(), mustBeNew ? "wbx" : "wb");
#endif
}

// Whether the existing file `path` may be written; if not, errno says why.
bool isWritable(const std::filesystem::path& path)
{
#if defined(_WIN32)
    return _waccess(path.c_str(), 2) == 0;
#else
    return access(path.c_str(), W_OK) == 0;
#endif
}

// Writes every piece, then pushes the data to the disk (not just to the
// system's cache), so a crash right after can't lose it. False on failure,
// with errno set.
bool writeAndSync(std::FILE* file, std::span<const std::string_view> pieces)
{
    // Pieces are rope leaves of about 1 KB: buffer them into big writes.
    std::setvbuf(file, nullptr, _IOFBF, 1 << 20);
    for (std::string_view piece : pieces)
    {
        if (!piece.empty() && std::fwrite(piece.data(), 1, piece.size(), file) != piece.size())
        {
            return false;
        }
    }
    if (std::fflush(file) != 0)
    {
        return false;
    }
#if defined(_WIN32)
    return _commit(_fileno(file)) == 0;
#else
    return fsync(fileno(file)) == 0;
#endif
}

// Makes the rename itself survive a crash (POSIX; best effort).
void syncFolder([[maybe_unused]] const std::filesystem::path& folder)
{
#if !defined(_WIN32)
    int fd = open(folder.empty() ? "." : folder.c_str(), O_RDONLY | O_DIRECTORY);
    if (fd >= 0)
    {
        fsync(fd);
        ::close(fd);
    }
#endif
}

// Writes the new contents to a temporary file beside `target`, ready to be
// renamed over it. Nothing (and no file left behind) if that isn't a safe
// way to save this file: no new file can be made in the folder, or the
// original's owner or permissions can't be given to it. An error if
// writing itself failed: then nothing else should be tried.
Result<std::optional<std::filesystem::path>> writeTemporary(const std::filesystem::path& target,
                                                            const std::optional<std::filesystem::file_status>& original,
                                                            std::span<const std::string_view> pieces,
                                                            int& createErrno)
{
    std::filesystem::path folder = target.parent_path();
    OpenFile file;
    std::filesystem::path temporary;
    for (int attempt = 0; attempt < 100 && !file.file; ++attempt)
    {
        // Hidden, and named for what it is if a crash ever leaves one.
        std::filesystem::path name = ".";
        name += target.filename();
        name += std::format(".osmium-save-{}", attempt);
        temporary = folder / name;
        errno = 0;
        file.file = openForWriting(temporary, true);
        if (!file.file && errno != EEXIST)
        {
            createErrno = errno;
            return std::nullopt; // the folder doesn't take new files
        }
    }
    if (!file.file)
    {
        return std::nullopt;
    }
    auto abandon = [&] {
        file.close();
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
    };

    if (original)
    {
#if !defined(_WIN32)
        // The same owner and group, if they aren't ours already. Only the
        // owner (or root) may give a file away, so this is where a file we
        // can write but don't own falls back to being written in place.
        struct stat info;
        if (stat(target.c_str(), &info) != 0)
        {
            abandon();
            return std::nullopt;
        }
        if ((info.st_uid != geteuid() || info.st_gid != getegid()) &&
            fchown(fileno(file.file), info.st_uid, info.st_gid) != 0)
        {
            abandon();
            return std::nullopt;
        }
#endif
        // Before any data goes in, so a private file is never readable by
        // others, even for a moment.
        std::error_code error;
        std::filesystem::permissions(temporary, original->permissions(), error);
        if (error)
        {
            abandon();
            return std::nullopt;
        }
    }

    errno = 0;
    bool written = writeAndSync(file.file, pieces);
    int failedErrno = errno;
    if (!written || !file.close())
    {
        failedErrno = failedErrno != 0 ? failedErrno : errno;
        abandon();
        return std::unexpected(writeError("write", target, failedErrno));
    }
    return temporary;
}

Result<void> writeInPlace(const std::filesystem::path& target, std::span<const std::string_view> pieces)
{
    errno = 0;
    OpenFile file{openForWriting(target, false)};
    if (!file.file)
    {
        return std::unexpected(fileError("open", target, errno));
    }
    errno = 0;
    if (!writeAndSync(file.file, pieces) || !file.close())
    {
        return std::unexpected(writeError("write", target, errno));
    }
    return {};
}

} // namespace

std::string pathText(const std::filesystem::path& path)
{
    std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

std::filesystem::path pathFromText(std::string_view text)
{
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

Result<std::vector<std::byte>> readFile(const std::filesystem::path& path)
{
    // std::ifstream takes a filesystem::path, which handles both UTF-8 paths
    // (Linux) and UTF-16 paths (Windows) for us. Streams don't throw unless
    // asked to, so this is fine without exceptions.
    errno = 0;
    std::ifstream file(path, std::ios::binary | std::ios::ate); // ate: start at the end, to get the size
    if (!file)
    {
        return std::unexpected(fileError("open", path, errno));
    }
    std::streamsize size = file.tellg();
    if (size < 0)
    {
        return std::unexpected(fileError("get the size of", path, errno));
    }
    file.seekg(0);

    std::vector<std::byte> bytes(static_cast<size_t>(size));
    errno = 0;
    if (!file.read(reinterpret_cast<char*>(bytes.data()), size))
    {
        return std::unexpected(fileError("read", path, errno));
    }
    return bytes;
}

std::optional<FileStamp> fileStamp(const std::filesystem::path& path)
{
    std::error_code error;
    std::filesystem::file_status status = std::filesystem::status(path, error);
    if (status.type() == std::filesystem::file_type::not_found)
    {
        return FileStamp{};
    }
    if (error || !std::filesystem::is_regular_file(status))
    {
        return std::nullopt;
    }
    FileStamp stamp{true, std::filesystem::last_write_time(path, error), 0};
    if (!error)
    {
        stamp.size = std::filesystem::file_size(path, error);
    }
    return error ? std::nullopt : std::optional(stamp);
}

Result<void> writeFile(const std::filesystem::path& path, std::span<const std::string_view> pieces)
{
    std::error_code error;
    // A symlink: write the file it points to, leaving the link as it is.
    std::filesystem::path target = path;
    if (std::filesystem::is_symlink(std::filesystem::symlink_status(path, error)))
    {
        target = std::filesystem::weakly_canonical(path, error);
        if (error)
        {
            return std::unexpected(writeError("follow the link", path, error));
        }
    }

    // No file there yet is fine (status reports it as an error).
    std::optional<std::filesystem::file_status> original;
    std::error_code statusError;
    std::filesystem::file_status status = std::filesystem::status(target, statusError);
    if (!statusError && std::filesystem::exists(status))
    {
        if (std::filesystem::is_directory(status))
        {
            return std::unexpected(writeError("write", target, std::make_error_code(std::errc::is_a_directory)));
        }
        // A rename needs permission on the folder, not the file, so it would
        // replace a read-only file without complaint.
        errno = 0;
        if (!isWritable(target))
        {
            return std::unexpected(
                errno == EACCES
                    ? Error{ErrorCode::FileSystem, std::format("couldn't write '{}': the file is read-only", pathText(target))}
                    : writeError("write", target, errno));
        }
        original = status;
    }

    // Other hard links would keep the old contents after a rename.
    std::error_code linkError;
    uintmax_t links = original ? std::filesystem::hard_link_count(target, linkError) : 1;
    if (!linkError && links <= 1)
    {
        int createErrno = 0;
        Result<std::optional<std::filesystem::path>> temporary = writeTemporary(target, original, pieces, createErrno);
        if (!temporary)
        {
            return std::unexpected(temporary.error()); // writing failed; the original is untouched
        }
        if (*temporary)
        {
            std::filesystem::rename(**temporary, target, error);
            if (!error)
            {
                syncFolder(target.parent_path());
                return {};
            }
            std::error_code ignored;
            std::filesystem::remove(**temporary, ignored);
            return std::unexpected(writeError("replace", target, error));
        }
        if (!original)
        {
            // A new file, and its folder won't take one.
            return std::unexpected(writeError("create", target, createErrno));
        }
    }
    return writeInPlace(target, pieces);
}

bool mayWrite(const std::filesystem::path& path)
{
    return isWritable(path); // which follows a link
}

// --- Creating, renaming, deleting -----------------------------------------------

namespace {

Error alreadyThere(const std::filesystem::path& path)
{
    return Error{ErrorCode::FileSystem, std::format("'{}' already exists", pathText(path.filename()))};
}

} // namespace

Result<void> createFile(const std::filesystem::path& path)
{
    errno = 0;
    OpenFile file{openForWriting(path, true)};
    if (!file.file)
    {
        return std::unexpected(errno == EEXIST ? alreadyThere(path) : writeError("create", path, errno));
    }
    return {};
}

Result<void> createFolder(const std::filesystem::path& path)
{
    std::error_code error;
    if (std::filesystem::create_directory(path, error))
    {
        return {};
    }
    // Without an error, it's a folder that was there already.
    bool exists = !error || error == std::errc::file_exists;
    return std::unexpected(exists ? alreadyThere(path) : writeError("create", path, error));
}

Result<void> renamePath(const std::filesystem::path& from, const std::filesystem::path& to)
{
#if defined(_WIN32)
    // Unlike std::filesystem::rename, it doesn't replace what's there. A
    // change of case only is fine.
    if (MoveFileExW(from.c_str(), to.c_str(), 0))
    {
        return {};
    }
    std::error_code error(static_cast<int>(GetLastError()), std::system_category());
    bool exists = error.value() == ERROR_ALREADY_EXISTS || error.value() == ERROR_FILE_EXISTS;
#else
    if (renameat2(AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), RENAME_NOREPLACE) == 0)
    {
        return {};
    }
    std::error_code error(errno, std::generic_category());
    bool exists = error == std::errc::file_exists;
    if (error == std::errc::invalid_argument || error == std::errc::function_not_supported)
    {
        // Some file systems can't do both in one step.
        std::error_code ignored;
        exists = std::filesystem::exists(std::filesystem::symlink_status(to, ignored));
        if (!exists)
        {
            std::filesystem::rename(from, to, error);
        }
    }
    if (!exists && !error)
    {
        return {};
    }
#endif
    return std::unexpected(exists ? alreadyThere(to) : writeError("rename", from, error));
}

Result<void> deletePath(const std::filesystem::path& path)
{
    std::error_code error;
    std::filesystem::remove_all(path, error);
    return error ? Result<void>(std::unexpected(writeError("delete", path, error))) : Result<void>();
}

bool isWithin(const std::filesystem::path& path, const std::filesystem::path& folder)
{
    return std::ranges::mismatch(folder, path).in1 == folder.end();
}

} // namespace osmium
