#pragma once

// Fuzzy matching, for lists filtered by typing (the command palette, and
// later the file finder): the typed characters must all appear, in order,
// but others may lie between them. "svas" matches "Save As".

#include <cstddef>
#include <optional>
#include <string_view>
#include <vector>

namespace osmium {

struct FuzzyMatch
{
    int score = 0;                 // higher is better; only for comparing matches of one query
    std::vector<size_t> positions; // the matched bytes of the text, in order
};

// Matches `query` in `text`, or nothing. Case doesn't matter (for ASCII
// letters), nor do spaces in the query. Of all the ways it could match, the
// best-scoring one is found: characters that start a word count for more,
// as do ones next to each other, and gaps count against it.
std::optional<FuzzyMatch> fuzzyMatch(std::string_view query, std::string_view text);

} // namespace osmium
