#pragma once

// Regular expressions, for searching (spec §10.6). Finding a match takes
// time in step with the text, whatever the pattern: it never goes back to try
// something else. That's why there are no back references (\1), and nothing
// that looks ahead or behind.
//
// The syntax is Perl's, as far as it goes: . [a-z] [^a-z] \d \w \s \D \W \S,
// ^ $ \b \B, (a|b) (?:a) (?<name>a), * + ? {2,5} and their lazy forms (*?),
// \n \t \x41 é \x{1F600}, and the flags (?i) (ignore case) and (?s) (the
// dot matches line breaks too).
//
// - ^ and $ are at each line's start and end.
// - A match only spans lines if the pattern has a \n in it (or \r, or (?s)):
//   else \s, [^x] and the like don't match line breaks.
// - \n is also "\r\n".
// - \w and \b take nearly all characters beyond ASCII for letters.
// - Bytes that aren't valid UTF-8 never match.

#include "core/Error.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace osmium {

namespace regex {
struct Program;
struct Programs;
} // namespace regex

// A range of bytes, [start, end).
struct RegexMatch
{
    size_t start = 0;
    size_t end = 0;
    bool operator==(const RegexMatch&) const = default;
};

// A pattern, ready to be used, by several threads at once too. Copies share
// it.
class Regex
{
public:
    struct Options
    {
        bool matchCase = true;
        bool wholeWords = false; // no match begins or ends within a word
    };
    // Fails with what's wrong with the pattern, for the user.
    static Result<Regex> compile(std::string_view pattern, Options options);

    size_t groupCount() const;
    std::optional<size_t> groupNamed(std::string_view name) const; // from 1

    // Where each group matched, and first the whole match, which must be one
    // that was found. `text` has it with at least the characters around it.
    std::vector<std::optional<RegexMatch>> groups(std::string_view text, RegexMatch match) const;

private:
    friend class RegexSearch;
    friend class RegexSet;
    explicit Regex(std::shared_ptr<const regex::Programs> compiled) : programs(std::move(compiled))
    {
    }
    std::shared_ptr<const regex::Programs> programs;
};

// A text to search, which needn't be in one piece.
struct RegexText
{
    struct Piece
    {
        std::string_view bytes;
        size_t start; // in the text
    };
    size_t size = 0;
    // Some piece with the byte at this offset. It's valid until the next call.
    std::function<Piece(size_t offset)> pieceAt;
};

// Finds matches. It remembers what it learned about the pattern, in up to
// about 4 MB, so it's worth keeping for the next text; for one thread.
class RegexSearch
{
public:
    explicit RegexSearch(const Regex& regex);
    ~RegexSearch();
    RegexSearch(RegexSearch&&) noexcept;
    RegexSearch& operator=(RegexSearch&&) noexcept;

    // The first match that's within [from, to). Also nothing if it was cancelled.
    std::optional<RegexMatch> find(const RegexText& text, size_t from, size_t to, const std::atomic<bool>& cancelled);

private:
    struct Tables;
    std::unique_ptr<Tables> tables;
};

// Several patterns, to find out which of them matches at a place in a text:
// all at once, however many there are. For one thread, as RegexSearch.
class RegexSet
{
public:
    static constexpr size_t mostPatterns = 2048;
    explicit RegexSet(std::span<const Regex> patterns); // at least one
    ~RegexSet();
    RegexSet(RegexSet&&) noexcept;
    RegexSet& operator=(RegexSet&&) noexcept;

    struct Match
    {
        size_t pattern; // its number, from 0
        size_t end;
    };
    // The first of the patterns that has a match beginning right at `offset`.
    // It may be empty.
    std::optional<Match> matchAt(std::string_view text, size_t offset);
    // Whether none can, before this byte, wherever that is.
    bool neverAt(uint8_t byte) const
    {
        return !canStart[byte];
    }

private:
    struct Compiled;
    std::unique_ptr<Compiled> compiled;
    std::array<bool, 256> canStart{};
};

// A pattern that matches just this text.
std::string regexEscaped(std::string_view text);

} // namespace osmium
