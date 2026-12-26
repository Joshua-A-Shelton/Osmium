#pragma once

// Whole-file reading. Small files (fonts, settings) are simplest to read in
// one go; large documents get their own path through the text buffer later.

#include "core/Error.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace osmium {

// A path as UTF-8 text, to show or log. Use this instead of path.string():
// on Windows that converts to the system's old 8-bit character set, and ends
// the program if the name has a character that isn't in it.
std::string pathText(const std::filesystem::path& path);
// The path that pathText gave this text for.
std::filesystem::path pathFromText(std::string_view text);

// Reads the entire file into memory.
Result<std::vector<std::byte>> readFile(const std::filesystem::path& path);

// Tells whether a file is still the one it was, without reading it.
struct FileStamp
{
    bool exists = false;
    std::filesystem::file_time_type written;
    uintmax_t size = 0;
    bool operator==(const FileStamp&) const = default;
};
// Nothing if it can't be told: the network is gone, say, or it isn't a file.
std::optional<FileStamp> fileStamp(const std::filesystem::path& path);

// Writes `pieces`, one after another, as the file's whole contents, safely
// (spec §13, M2; Vim's `backupcopy=auto`):
//
// - A symlink is followed: the file it points to is what's written.
// - A file the user may not write (a read-only one) is refused.
// - Normally the data goes to a new file beside the original, is flushed to
//   the disk, takes the original's permissions (and owner), and is renamed
//   over it. A crash or a full disk never leaves a half-written file.
// - Where a rename would break something, the file is written in place
//   instead: it has other hard links, its owner or group can't be given to
//   the new file, or no new file can be made in its folder.
//
// If writing fails, the original is left as it was (except when writing in
// place, where it may be cut short).
Result<void> writeFile(const std::filesystem::path& path, std::span<const std::string_view> pieces);

// Whether writeFile() may write an existing file.
bool mayWrite(const std::filesystem::path& path);

// These three never overwrite anything: they fail if something is there.
Result<void> createFile(const std::filesystem::path& path); // an empty one
Result<void> createFolder(const std::filesystem::path& path);
// Renames a file or folder, or moves it within a drive.
Result<void> renamePath(const std::filesystem::path& from, const std::filesystem::path& to);

// Deletes a file, or a folder with all that's in it, for good. Of a link,
// only the link itself.
Result<void> deletePath(const std::filesystem::path& path);

// Whether `path` is `folder` itself, or in it at any depth, going by the
// text of the paths.
bool isWithin(const std::filesystem::path& path, const std::filesystem::path& folder);

} // namespace osmium
