#include "core/FileLock.h"

#include "core/File.h"

#include <cerrno>
#include <format>
#include <system_error>
#include <utility>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace osmium {

Result<std::optional<FileLock>> FileLock::take(const std::filesystem::path& path)
{
    auto failed = [&](int error) {
        return fail(ErrorCode::FileSystem, std::format("couldn't lock {}: {}", pathText(path),
                                                       std::error_code(error, std::system_category()).message()));
    };
#if defined(_WIN32)
    // Nobody else can open it as long as this is open.
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        DWORD error = GetLastError();
        if (error == ERROR_SHARING_VIOLATION)
        {
            return std::nullopt;
        }
        return failed(static_cast<int>(error));
    }
#else
    int file = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (file < 0)
    {
        return failed(errno);
    }
    if (flock(file, LOCK_EX | LOCK_NB) != 0)
    {
        int error = errno;
        close(file);
        if (error == EWOULDBLOCK)
        {
            return std::nullopt;
        }
        return failed(error);
    }
#endif
    return FileLock(file);
}

FileLock::FileLock(FileLock&& other) noexcept : handle(std::exchange(other.handle, none))
{
}

FileLock& FileLock::operator=(FileLock&& other) noexcept
{
    std::swap(handle, other.handle);
    return *this;
}

FileLock::~FileLock()
{
    if (handle != none)
    {
#if defined(_WIN32)
        CloseHandle(handle);
#else
        close(handle);
#endif
    }
}

} // namespace osmium
