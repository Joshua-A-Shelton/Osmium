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
    std::vector<uint64_t> offsets; // where each replacement is, in the new text
    std::string originals;         // what was there: all as long as the query
    size_t newText = 0;            // its hash: anything else has been changed since
};

struct NewText
{
    std::string text;
    Replaced replaced;
};
// Replaces the matches at these offsets (ascending). Nothing if they aren't
// all matches any more.
std::optional<NewText> replaceMatches(std::string_view text, const Replacing& what, std::span<const uint64_t> offsets);
// The text as it was. Nothing if it has been changed since.
std::optional<std::string> restoreMatches(std::string_view text, const Replacing& what, const Replaced& replaced);

// The same with a file. Nothing if it was changed; then it's left alone.
Result<std::optional<Replaced>> replaceInFile(const std::filesystem::path& path, const Replacing& what,
                                              std::span<const uint64_t> offsets);
Result<bool> restoreFile(const std::filesystem::path& path, const Replacing& what, const Replaced& replaced);

} // namespace osmium::project
