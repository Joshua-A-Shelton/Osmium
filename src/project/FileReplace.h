#pragma once

// Replaces what was found in a file, on disk, and takes it back (spec
// §10.6). For a worker.

#include "buffer/TextSearch.h"
#include "core/Error.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace osmium::project {

struct Replacing
{
    buffer::SearchQuery query;
    std::string replacement;
};

// What it takes to undo it.
struct Replaced
{
    struct Place
    {
        size_t offset; // in the new text
        size_t newLength;
        size_t oldLength;
    };
    std::vector<Place> places;
    std::string originals; // what was there, one after another
    size_t newText = 0;    // its hash: anything else has been changed since
};

struct NewText
{
    std::string text;
    Replaced replaced;
};
// Replaces these matches (ascending). Nothing if they aren't all matches any
// more.
std::optional<NewText> replaceMatches(std::string_view text, const Replacing& what,
                                      std::span<const buffer::TextRange> matches);
// The text as it was. Nothing if it has been changed since.
std::optional<std::string> restoreMatches(std::string_view text, const Replaced& replaced);

// The same with a file. Nothing if it was changed; then it's left alone.
Result<std::optional<Replaced>> replaceInFile(const std::filesystem::path& path, const Replacing& what,
                                              std::span<const buffer::TextRange> matches);
Result<bool> restoreFile(const std::filesystem::path& path, const Replaced& replaced);

} // namespace osmium::project
