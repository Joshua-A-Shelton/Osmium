#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "core/Fuzzy.h"

#include <cctype>
#include <random>
#include <string>

using osmium::FuzzyMatch;
using osmium::fuzzyMatch;

namespace {

// The text with the matched characters in brackets, or "no".
std::string shown(std::string_view query, std::string_view text)
{
    auto match = fuzzyMatch(query, text);
    if (!match)
    {
        return "no";
    }
    std::string out;
    size_t next = 0;
    for (size_t i = 0; i < text.size(); ++i)
    {
        bool matched = next < match->positions.size() && match->positions[next] == i;
        next += matched ? 1 : 0;
        out += matched ? std::string("[") + text[i] + "]" : std::string(1, text[i]);
    }
    return out;
}

int score(std::string_view query, std::string_view text)
{
    auto match = fuzzyMatch(query, text);
    return match ? match->score : -1000;
}

} // namespace

TEST_CASE("fuzzy: what matches, and where")
{
    CHECK(shown("svas", "Save As") == "[S]a[v]e [A][s]");
    CHECK(shown("SAVE", "Save As") == "[S][a][v][e] As");
    CHECK(shown("save as", "Save As") == "[S][a][v][e] [A][s]");
    CHECK(shown("", "Save") == "Save");
    CHECK(shown("  ", "Save") == "Save");
    CHECK(shown("sx", "Save") == "no");
    CHECK(shown("vs", "Save") == "no"); // in order
    CHECK(shown("saves", "Save") == "no");
    CHECK(shown("a", "") == "no");
    // The best way, not the first one: words rather than stray letters.
    CHECK(shown("dl", "Add Line") == "Ad[d] [L]ine");
    CHECK(shown("cur", "Back Up Cursor") == "Back Up [C][u][r]sor");
    CHECK(shown("fs", "fileSession") == "[f]ile[S]ession");
    CHECK(shown("é", "Café") != "no");
}

TEST_CASE("fuzzy: better matches score higher")
{
    CHECK(score("re", "Redo") > score("re", "Save Here"));
    CHECK(score("dwl", "Delete Word Left") > score("dwl", "Endwall"));
    CHECK(score("save", "Save As") > score("save", "Select a Vowel"));
    CHECK(score("ab", "a-b") > score("ab", "a---b"));
}

TEST_CASE("fuzzy: finds the best score there is")
{
    // Against trying every way of matching, with the same scoring.
    auto startsWord = [](std::string_view t, size_t i) {
        auto word = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0; };
        bool upper = std::isupper(static_cast<unsigned char>(t[i])) != 0;
        return word(t[i]) && (i == 0 || !word(t[i - 1]) || (upper && !std::isupper(static_cast<unsigned char>(t[i - 1]))));
    };
    std::mt19937 random(1);
    auto pick = [&](std::string_view from, size_t length) {
        std::string s;
        while (s.size() < length)
        {
            s += from[random() % from.size()];
        }
        return s;
    };
    int matched = 0;
    for (int round = 0; round < 3000; ++round)
    {
        std::string text = pick("abAB ", 1 + random() % 10);
        std::string query = pick("ab", 1 + random() % 4);
        int best = -100000;
        for (unsigned bits = 0; bits < 1u << text.size(); ++bits)
        {
            std::vector<size_t> at;
            for (size_t i = 0; i < text.size(); ++i)
            {
                if (bits >> i & 1)
                {
                    at.push_back(i);
                }
            }
            if (at.size() != query.size())
            {
                continue;
            }
            int total = 0;
            for (size_t q = 0; q < at.size(); ++q)
            {
                if (std::tolower(text[at[q]]) != query[q])
                {
                    total = -100000;
                    break;
                }
                total += 8 + (startsWord(text, at[q]) ? 12 : 0);
                if (q > 0)
                {
                    size_t skipped = at[q] - at[q - 1] - 1;
                    total += skipped == 0 ? 10 : -4 - static_cast<int>(skipped);
                }
            }
            best = std::max(best, total);
        }
        auto match = fuzzyMatch(query, text);
        INFO(query << " in " << text);
        REQUIRE(match.has_value() == (best > -100000));
        if (match)
        {
            ++matched;
            REQUIRE(match->score == best);
        }
    }
    CHECK(matched > 500);
}
