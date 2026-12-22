#pragma once

// Shared by the tests of Buffer and TextState. Include doctest first.

#include "editor/TextState.h"

#include <chrono>
#include <string>
#include <string_view>
#include <utility>

namespace osmium::editor::testing {

// A clock the test moves by hand, for undo grouping.
struct FakeClock
{
    std::chrono::steady_clock::time_point now{};
    void advance(std::chrono::milliseconds by)
    {
        now += by;
    }
};

inline Buffer makeBuffer(std::string_view text, FakeClock* clock = nullptr, LineEnding ending = LineEnding::Lf)
{
    Document document;
    document.text = osmium::buffer::Rope(text);
    document.lineEnding = ending;
    document.widestLine = 0;
    Buffer::Clock tick = clock ? Buffer::Clock([clock] { return clock->now; })
                               : Buffer::Clock(std::chrono::steady_clock::now);
    return Buffer(std::move(document), 4, tick);
}

inline std::string textOf(const Buffer& buffer)
{
    return buffer.text().text();
}

inline size_t head(const TextState& state)
{
    return state.primaryCursor().head;
}

// Every cursor sorted, apart, and on a character boundary.
inline void checkCursors(const TextState& state)
{
    const Buffer& buffer = state.buffer();
    auto cursors = state.cursors();
    REQUIRE(!cursors.empty());
    for (size_t i = 0; i < cursors.size(); ++i)
    {
        for (size_t offset : {cursors[i].head, cursors[i].anchor})
        {
            REQUIRE(offset <= buffer.text().size());
            // On a boundary: stepping forward then back returns here.
            if (offset < buffer.text().size())
            {
                REQUIRE(buffer.previousBoundary(buffer.nextBoundary(offset)) == offset);
            }
        }
        if (i > 0)
        {
            REQUIRE(cursors[i - 1].end() <= cursors[i].start());
            REQUIRE(cursors[i - 1].start() < cursors[i].start());
        }
    }
}

} // namespace osmium::editor::testing
