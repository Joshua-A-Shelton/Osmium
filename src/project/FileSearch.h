#pragma once

// Finds a text in one file, for the Search panel (spec §10.6). For a worker.

#include "buffer/TextSearch.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace osmium::project {

// A line with at least one match. There may be very many, so it's small: the
// texts and the matches are in the FileMatches.
struct FoundLine
{
    uint64_t offset;     // in the file's text, as UTF-8: where the text that's shown begins
    uint32_t number;     // from 0
    uint32_t textStart;  // in FileMatches::text
    uint32_t firstMatch; // in FileMatches::matches
    bool isCut;          // there's more of the line before the text, not just blanks
};

struct FileMatches
{
    size_t index = 0; // in the FileList
    std::vector<FoundLine> lines;
    std::vector<buffer::TextRange> matches; // in the file's text too; they may go on past their line
    std::string text;              // the lines' texts, one after another

    std::string_view textOf(size_t line) const;
    std::span<const buffer::TextRange> matchesOf(size_t line) const;
};

// The lines with matches. The text of a very long line is only a part of it,
// with the first match.
FileMatches findInText(std::string_view text, buffer::Searcher& searcher, const std::atomic<bool>& cancelled,
                     size_t most = buffer::mostMatches);

struct SearchedFile
{
    FileMatches found;
    bool isMissed = false; // it couldn't be read, or is too large to look at
};
// A file that isn't text (it has a zero byte near its start, as git decides
// it; for UTF-16, a zero character) has no matches.
SearchedFile searchFile(const std::filesystem::path& path, buffer::Searcher& searcher,
                        const std::atomic<bool>& cancelled, size_t most = buffer::mostMatches);

constexpr uintmax_t largestSearched = 100 * 1024 * 1024; // bytes

} // namespace osmium::project
