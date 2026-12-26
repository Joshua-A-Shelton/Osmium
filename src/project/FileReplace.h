#pragma once

// Replaces what was found in a file, on disk, and takes it back (spec
// §10.6). For a worker.

#include "buffer/TextSearch.h"
#include "core/Error.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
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
// Replaces these places (ascending), if the old name is at all of them.
std::optional<NewText> replaceName(std::string_view text, std::string_view oldName, std::string_view newName,
                                   std::span<const buffer::TextRange> places);
// The text as it was. Nothing if it has been changed since.
std::optional<std::string> restoreMatches(std::string_view text, const Replaced& replaced);

// Writes what `change` makes of a file's text. Nothing if that's nothing, or another
// program changed the file meanwhile; then it's left alone.
Result<std::optional<Replaced>> changeFile(const std::filesystem::path& path,
                                           const std::function<std::optional<NewText>(std::string_view text)>& change);
// Whether a file's text is one that `isRight`.
Result<bool> canChange(const std::filesystem::path& path, const std::function<bool(std::string_view text)>& isRight);
Result<bool> restoreFile(const std::filesystem::path& path, const Replaced& replaced);

} // namespace osmium::project
