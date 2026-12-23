#pragma once

// Runs a pattern's program over text, one table lookup for each byte (spec
// §10.6). Only for Regex.cpp.
//
// The program could be at several of its instructions at once. Such a list
// of them is a state, and which one comes after it for which byte is always
// the same: so it's only worked out the first time, and then it's in the
// table. When that's full it starts over, so its memory has a limit, and the
// time still grows in step with the text.

#include "core/RegexProgram.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace osmium::regex {

class Table
{
public:
    // It must outlive the table. Going forward, the first match counts, and
    // of those the one the pattern prefers; backward, the longest.
    explicit Table(const Program& program);

    using State = uint32_t;
    static constexpr State unknown = 0;
    static constexpr State dead = 1; // no more matches from here
    // Added to a state: there was a match before the byte that led to it.
    static constexpr State matched = 1u << 31;
    // With that, a set's program also says which of its patterns it was.
    static constexpr uint32_t mostPatterns = 1u << 11;
    static constexpr State patternOf(State state)
    {
        return (state & ~matched) >> patternShift;
    }
    static constexpr State without(State state) // a match
    {
        return state & ((1u << patternShift) - 1);
    }

    // `behind`: what's there on the side it comes from.
    State startState(Beside behind);
    // For the next byte, in the program's direction.
    State next(State state, uint8_t byte)
    {
        State result = cells[state + classOf[byte]];
        return result != unknown ? result : work(state, byte);
    }
    State nextAtEnd(State state) // of the text
    {
        State result = cells[state + classes];
        return result != unknown ? result : work(state, atEnd);
    }
    // For the inner loop: it may be `unknown`, and then next() finds out.
    State peek(State state, uint8_t byte) const
    {
        return cells[state + classOf[byte]];
    }
    // Neither unknown nor dead nor with a match.
    bool isPlain(State state) const
    {
        return state - width < matched - width;
    }

private:
    static constexpr uint32_t atEnd = 256; // in place of a byte
    static constexpr uint32_t patternShift = 20; // the table has fewer cells

    State work(State state, uint32_t byte);
    State stateFor(Beside behind); // with `list`
    void clear();

    const Program& program;
    std::array<uint8_t, 256> classOf{}; // bytes that are the same to the program
    uint32_t classes = 0;
    uint32_t width; // of a row: the classes, and the end
    std::array<Beside, besideCount> besides{}; // those that are the same to it, by one of them

    // A state is where its row begins in `cells`.
    std::vector<State> cells;
    struct Row
    {
        uint32_t start; // in `lists`
        uint32_t size;
        Beside behind;
    };
    std::vector<Row> rows;
    std::vector<uint32_t> lists;                        // of instructions, the preferred ones first
    std::unordered_multimap<uint64_t, State> byContent; // its hash
    std::array<State, besideCount> starts{};
    uint32_t clears = 0;

    // For work().
    std::vector<uint32_t> list;
    std::vector<uint32_t> stack;
    std::vector<uint32_t> visited; // when each instruction was
    std::vector<uint32_t> listed;
    uint32_t round = 0;
};

} // namespace osmium::regex
