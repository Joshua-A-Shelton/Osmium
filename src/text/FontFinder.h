#pragma once

// Finds an installed font by its name, in the system's font folders (spec
// §4.1: our own scan, without fontconfig). Only as much of each file is read
// as its names take, and files with a fitting name first, so that mostly
// just a few are looked at.

#include "core/Error.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace osmium::text {

struct FontNames
{
    std::vector<std::string> families; // "Segoe UI Semibold", and "Segoe UI" too if that's what it belongs to
    std::string fullName;              // "Noto Sans Bold"
    uint16_t weight = 400;             // 400 is regular, 700 is bold
    bool isItalic = false;
    bool hasOutlines = false; // that text::Font can read
};
// Font collections (.ttc) aren't read, as text::Font can't.
Result<FontNames> readFontNames(const std::filesystem::path& path);

// The file of the font with this name: its family's, and then the upright one
// that's nearest to regular, or its full name. Case doesn't matter. Nothing
// if there's none.
std::optional<std::filesystem::path> findFont(std::span<const std::filesystem::path> folders, std::string_view name);

} // namespace osmium::text
