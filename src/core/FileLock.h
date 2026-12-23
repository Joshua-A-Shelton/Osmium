#pragma once

// A lock that one running Osmium holds, so others can tell that it's there
// (spec §10.7). The system lets go of it when the program ends, however that
// happens, so there are no stale locks.
//
// It's a file that's kept open. The file itself stays when the lock goes.

#include "core/Error.h"

#include <filesystem>
#include <optional>

namespace osmium {

class FileLock
{
public:
    // Takes the lock, and makes the file if it's missing. Nothing if someone
    // has it already, even this program. Never waits.
    static Result<std::optional<FileLock>> take(const std::filesystem::path& path);

    FileLock(FileLock&& other) noexcept;
    FileLock& operator=(FileLock&& other) noexcept;
    ~FileLock();

private:
#if defined(_WIN32)
    using Handle = void*;
    static constexpr Handle none = nullptr;
#else
    using Handle = int;
    static constexpr Handle none = -1;
#endif
    explicit FileLock(Handle file) : handle(file)
    {
    }

    Handle handle = none;
};

} // namespace osmium
