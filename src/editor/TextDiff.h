#pragma once

// What changed between two versions of a text, for taking over a file that
// another program changed (spec §10.6) without disturbing the rest of it.

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace osmium::editor {

// The bytes [start, end) of the old text become `text`.
struct Replacement
{
    size_t start;
    size_t end;
    std::string text;
};

// The replacements that lead from one text to the other, from first to last,
// with a stretch of equal lines between each two. None if they're the same.
// As few lines as possible are replaced; but if more than `mostChanges` are
// different, everything from the first to the last of them is one
// replacement, as finding the fewest would take too long.
//
// Slow for large texts, so it's for a worker.
std::vector<Replacement> differences(std::string_view before, std::string_view after, size_t mostChanges = 1000);

} // namespace osmium::editor
