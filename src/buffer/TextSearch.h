#pragma once

// Finds a text or a pattern (core/Regex.h) in a Rope, or in a file that was
// read (spec §10.6), and makes what a match is replaced with. For a worker, on
// a snapshot.

#include "buffer/Rope.h"
#include "core/Regex.h"

#include <atomic>
#include <cstddef>
#include <memory>
#include <optional>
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
    bool isRegex = false;    // the text is a pattern
    bool operator==(const SearchQuery&) const = default;
};

struct SearchResult
{
    std::vector<TextRange> matches; // in order, never overlapping
    bool isCut = false;             // there are more
};

// Enough for anyone to look through; each takes 16 bytes.
constexpr size_t mostMatches = 1'000'000;

// Searches one text after another for the same. It's for one thread, and
// worth keeping: a pattern's search is faster once it has seen some text.
class Searcher
{
public:
    explicit Searcher(SearchQuery query);

    // All matches within `range`, or `most` of them. None if the query's text
    // is empty, or a pattern that isn't valid. Gives up once `cancelled` is set.
    SearchResult findAll(const Rope& text, TextRange range, const std::atomic<bool>& cancelled,
                         size_t most = mostMatches);
    // The same, in all of a text.
    SearchResult findAll(std::string_view text, const std::atomic<bool>& cancelled, size_t most = mostMatches);

private:
    SearchResult findPattern(const RegexText& text, TextRange range, const std::atomic<bool>& cancelled, size_t most);

    SearchQuery query;
    std::optional<RegexSearch> regex;
};

// For a single search.
SearchResult findAll(const Rope& text, const SearchQuery& query, TextRange range, const std::atomic<bool>& cancelled,
                     size_t most = mostMatches);
// The same, in all of a text.
SearchResult findAll(std::string_view text, const SearchQuery& query, const std::atomic<bool>& cancelled,
                     size_t most = mostMatches);

// What's wrong with the query, if it's a pattern that isn't valid; else "".
// For showing it: it remembers the answer for the latest one.
class QueryCheck
{
public:
    const std::string& problem(const SearchQuery& query);

private:
    SearchQuery checked;
    std::string found;
};

// Makes what takes a match's place. If the query is a pattern, that may have
// something of the match in it: $1 or ${1} for what group 1 matched, ${name},
// $0 for all of it; $$ is a dollar sign. \n is a line break then, \t a tab and
// \\ a backslash. What isn't any of these stays as it is.
class Replacer
{
public:
    // `lineBreak`: as the text has them.
    Replacer(const SearchQuery& query, std::string_view replacement, std::string_view lineBreak = "\n");

    std::string textFor(const Rope& text, const TextRange& match) const;
    std::string textFor(std::string_view text, const TextRange& match) const;

private:
    struct Part
    {
        std::string text;
        std::optional<size_t> group; // after the text
    };
    void parse(std::string_view replacement, std::string_view lineBreak);
    std::optional<size_t> parseGroup(std::string_view& rest) const;

    std::optional<Regex> regex;
    std::vector<Part> parts;
    bool usesGroups = false; // other than the whole match
};

} // namespace osmium::buffer
