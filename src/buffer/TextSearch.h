#pragma once

// Finds a text in a Rope, or in a file that was read (spec §10.6). For a
// worker, on a snapshot.

#include "buffer/Rope.h"

#include <atomic>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace osmium::buffer {

// A range of bytes, [start, end).
struct TextRange
{
    size_t start = 0;
    size_t end = 0;
    bool operator==(const TextRange&) const = default;
};

struct SearchQuery
{
    std::string text; // valid UTF-8
    bool matchCase = false;
    bool wholeWords = false; // not as a part of a longer one
    bool operator==(const SearchQuery&) const = default;
};

struct SearchResult
{
    std::vector<TextRange> matches; // in order, never overlapping
    bool isCut = false;             // there are more
};

// Enough for anyone to look through; each takes 16 bytes.
constexpr size_t mostMatches = 1'000'000;

// All matches within `range`, or `most` of them. None if the query's text is
// empty. Gives up once `cancelled` is set.
SearchResult findAll(const Rope& text, const SearchQuery& query, TextRange range, const std::atomic<bool>& cancelled,
                     size_t most = mostMatches);
// The same, in all of a text.
SearchResult findAll(std::string_view text, const SearchQuery& query, const std::atomic<bool>& cancelled,
                     size_t most = mostMatches);

} // namespace osmium::buffer
