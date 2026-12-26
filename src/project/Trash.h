#pragma once

// Moving files to the system's trash, from where its file manager can put
// them back (spec §10.6).
//
// On Linux it follows the freedesktop.org Trash specification, as KDE and
// GNOME do; on Windows the system does it (IFileOperation).

#include "core/Error.h"

#include <filesystem>
#include <string_view>

namespace osmium::project {

// What people call it here.
#if defined(_WIN32)
constexpr std::string_view trashName = "Recycle Bin";
constexpr std::string_view trashTitle = "Recycle Bin"; // on a button
#else
constexpr std::string_view trashName = "trash";
constexpr std::string_view trashTitle = "Trash";
#endif

// Moves a file or folder (of a link, the link itself) there. False if there's
// no trash for it, on some network drives for example: then nothing has
// happened. Slow, so it's for a worker. `path` must be absolute.
Result<bool> moveToTrash(const std::filesystem::path& path);

} // namespace osmium::project
