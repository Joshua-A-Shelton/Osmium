#include "core/Fuzzy.h"

#include <algorithm>
#include <limits>
#include <string>

namespace osmium {

namespace {

constexpr int matchScore = 8;
constexpr int wordStartBonus = 12;
constexpr int adjacentBonus = 10;
constexpr int gapStartPenalty = 4;
constexpr int gapPenalty = 1; // for each character skipped
constexpr int impossible = std::numeric_limits<int>::min() / 2;

bool isUpper(char c)
{
    return c >= 'A' && c <= 'Z';
}
char lower(char c)
{
    return isUpper(c) ? static_cast<char>(c - 'A' + 'a') : c;
}
bool isWordCharacter(char c)
{
    return (lower(c) >= 'a' && lower(c) <= 'z') || (c >= '0' && c <= '9') || static_cast<unsigned char>(c) >= 0x80;
}
// "Save As", "save_as" and "saveAs" all have a word starting at the a.
bool startsWord(std::string_view text, size_t i)
{
    if (!isWordCharacter(text[i]))
    {
        return false;
    }
    return i == 0 || !isWordCharacter(text[i - 1]) || (isUpper(text[i]) && !isUpper(text[i - 1]));
}

} // namespace

std::optional<FuzzyMatch> fuzzyMatch(std::string_view query, std::string_view text)
{
    std::string wanted;
    for (char c : query)
    {
        if (c != ' ')
        {
            wanted += lower(c);
        }
    }
    if (wanted.empty())
    {
        return FuzzyMatch{};
    }

    // A quick look first: most texts don't match at all.
    size_t found = 0;
    for (size_t i = 0; i < text.size() && found < wanted.size(); ++i)
    {
        found += lower(text[i]) == wanted[found] ? 1 : 0;
    }
    if (found < wanted.size())
    {
        return std::nullopt;
    }

    // One row per wanted character q: at each text position i, the best
    // score of a match whose q-th character is at i, and where the one
    // before it is then.
    struct Cell
    {
        int score = impossible;
        size_t previous = 0;
    };
    const size_t width = text.size();
    std::vector<Cell> cells(wanted.size() * width);
    for (size_t q = 0; q < wanted.size(); ++q)
    {
        Cell* row = &cells[q * width];
        const Cell* above = q > 0 ? row - width : nullptr;
        // The best place for the character before, at least one skipped
        // character away; it loses a little with every step.
        int farScore = impossible;
        size_t farAt = 0;
        for (size_t i = q; i < width; ++i)
        {
            if (above && i >= 2)
            {
                farScore = std::max(farScore - gapPenalty, impossible);
                if (int score = above[i - 2].score - gapStartPenalty - gapPenalty; score > farScore)
                {
                    farScore = score;
                    farAt = i - 2;
                }
            }
            if (lower(text[i]) != wanted[q])
            {
                continue;
            }
            Cell cell{0, 0}; // for the first: what comes before the match costs nothing
            if (above)
            {
                cell = {farScore, farAt};
                if (int score = above[i - 1].score + adjacentBonus; score >= cell.score)
                {
                    cell = {score, i - 1};
                }
                if (cell.score < impossible / 2)
                {
                    continue; // nowhere for the ones before
                }
            }
            cell.score += matchScore + (startsWord(text, i) ? wordStartBonus : 0);
            row[i] = cell;
        }
    }

    const Cell* last = &cells[(wanted.size() - 1) * width];
    const Cell* best = std::max_element(last, last + width, [](const Cell& a, const Cell& b) { return a.score < b.score; });
    FuzzyMatch match{best->score, std::vector<size_t>(wanted.size())};
    size_t at = static_cast<size_t>(best - last);
    for (size_t q = wanted.size(); q-- > 0;)
    {
        match.positions[q] = at;
        at = cells[q * width + at].previous;
    }
    return match;
}

} // namespace osmium
