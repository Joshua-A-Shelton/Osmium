#pragma once

// What a pattern becomes: a program that matches text byte by byte. Only for
// Regex.cpp and RegexTable.cpp, which run it.
//
// It's a list of instructions, each with what comes after it. A Split goes
// two ways, the first of which is preferred. Characters are the bytes they
// have in UTF-8, so nothing needs decoding while it runs.

#include "core/Error.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace osmium::regex {

// What must be so at a place in the text; it takes none of it.
enum class Check : uint8_t
{
    LineStart,
    LineEnd, // before "\r\n" too
    WordEdge,
    NoWordEdge,
    NotInWord,      // for whole words
    CharacterStart, // not within one, or within "\r\n"
};

// What's on one side of a place, as far as checks go by it.
enum class Beside : uint8_t
{
    Nothing, // the text begins or ends there
    LineFeed,
    CarriageReturn,
    Word,
    LaterByte, // of a character with several; those are all taken for word characters
    Other,
};
constexpr size_t besideCount = 6;
Beside besideOf(uint8_t byte);
bool holds(Check check, Beside before, Beside after);

struct Instruction
{
    enum class Kind : uint8_t
    {
        Byte,  // from `low` to `high`
        Split, // to `next`, or else `other`
        Mark,  // the place is where group `other` / 2 begins, or ends if it's odd
        Check,
        Match, // the end; in a set, of the pattern `other`
    };
    Kind kind = Kind::Match;
    uint8_t low = 0;
    uint8_t high = 0;
    Check check = Check::LineStart;
    uint32_t next = 0;
    uint32_t other = 0;
};

struct Program
{
    std::vector<Instruction> code;
    uint32_t start = 0;       // for a match that begins right here
    uint32_t searchStart = 0; // or here or later
    // It matches from the end to the beginning: to find where a match that
    // ends somewhere begins.
    bool isBackward = false;
};

struct Programs
{
    Program forward;
    Program backward; // without groups
    size_t groups = 0;
    std::vector<std::string> groupNames; // of each group, from 1; empty: it has none
};

// One that matches any of these, right where it's started. If several do, the
// first of them counts.
Program anyOf(const std::vector<const Program*>& programs);

// Fails with what's wrong with the pattern.
Result<Programs> compile(std::string_view pattern, bool matchCase, bool wholeWords);

} // namespace osmium::regex
