#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "core/Regex.h"

#include <atomic>
#include <random>
#include <string>
#include <string_view>

using namespace osmium;

namespace {

// All matches: "0-2 4-4". Of an invalid pattern, what's wrong. The text is
// given to it in small pieces.
std::string find(std::string_view pattern, std::string_view text, Regex::Options options = {})
{
    Result<Regex> regex = Regex::compile(pattern, options);
    if (!regex)
    {
        return regex.error().message;
    }
    RegexSearch search(*regex);
    std::string piece;
    auto pieceAt = [&](size_t offset) {
        piece = text.substr(offset / 3 * 3, 3);
        return RegexText::Piece{piece, offset / 3 * 3};
    };
    const std::atomic<bool> never = false;
    std::string out;
    for (size_t from = 0; from <= text.size();)
    {
        std::optional<RegexMatch> match = search.find({text.size(), pieceAt}, from, text.size(), never);
        if (!match)
        {
            break;
        }
        out += (out.empty() ? "" : " ") + std::to_string(match->start) + "-" + std::to_string(match->end);
        from = match->end + (match->start == match->end ? 1 : 0);
    }
    return out;
}

// What the groups have in the first match; "-" if one has nothing.
std::string groups(std::string_view pattern, std::string_view text)
{
    Result<Regex> regex = Regex::compile(pattern, {});
    REQUIRE(regex);
    const std::atomic<bool> never = false;
    auto pieceAt = [&](size_t) { return RegexText::Piece{text, 0}; };
    std::optional<RegexMatch> match = RegexSearch(*regex).find({text.size(), pieceAt}, 0, text.size(), never);
    REQUIRE(match);
    std::string out;
    for (const std::optional<RegexMatch>& group : regex->groups(text, *match))
    {
        out += (out.empty() ? "" : " ") + (group ? std::string(text.substr(group->start, group->end - group->start)) : "-");
    }
    return out;
}

} // namespace

TEST_CASE("regex: what the parts of a pattern match")
{
    CHECK(find("abc", "xabcabc") == "1-4 4-7");
    CHECK(find("a.c", "abc a\nc aéc") == "0-3 8-12");
    CHECK(find("[a-c]+", "xabcd") == "1-4");
    CHECK(find("[^a-c\\d]+", "ab1xyc") == "3-5");
    CHECK(find("[]a-]+", "x]-ab") == "1-4");
    CHECK(find("[\\]\\-]+", "x]-ab") == "1-3");
    CHECK(find("\\d\\D\\w\\W\\s\\S", "1xy! z") == "0-6");
    CHECK(find("\\x41\\u00e9\\x{1F600}\\t", "Aé😀\t") == "0-8");
    CHECK(find("a|b|", "xab") == "0-0 1-2 2-3 3-3");
    CHECK(find("a{2}", "aaaaa") == "0-2 2-4");
    CHECK(find("a{2,3}", "aaaaa") == "0-3 3-5");
    CHECK(find("a{2,}", "a aaaaa") == "2-7");
    CHECK(find("a{,2}{x", "a{,2}{x") == "0-7"); // no repeats
    CHECK(find("<.*?>", "<a><b>") == "0-3 3-6");
    CHECK(find("<.*>", "<a><b>") == "0-6");
    CHECK(find("\\$\\(\\_", "$(_") == "0-3");
    CHECK(find("", "ab") == "0-0 1-1 2-2");
}

TEST_CASE("regex: the leftmost match, and of those the one the pattern prefers")
{
    CHECK(find("a|ab", "ab") == "0-1");
    CHECK(find("ab|a", "ab") == "0-2");
    CHECK(find("b|abc|a", "abc") == "0-3");
    CHECK(find("(a|ab)(c|bcd)", "abcd") == "0-4");
    CHECK(find("a(.*b)?", "a..b..") == "0-4");
    CHECK(find("a??b", "aab") == "1-3");
    CHECK(find("(a*)*", "aa") == "0-2 2-2");
    CHECK(find("(|a)+", "aa") == "0-0 1-1 2-2");
}

TEST_CASE("regex: checks")
{
    CHECK(find("^a", "aa\na") == "0-1 3-4");
    CHECK(find("a$", "aa\na") == "1-2 3-4");
    CHECK(find("^$", "\na\n\nb") == "0-0 3-3");
    CHECK(find("\\bca", "cat concat éca") == "0-2");
    CHECK(find("\\Bca", "cat concat éca") == "7-9 13-15");
    CHECK(find("cat|cats", "cats cat", {.wholeWords = true}) == "0-4 5-8");
    CHECK(find("-", "a-b", {.wholeWords = true}) == "1-2");
}

TEST_CASE("regex: ignoring case")
{
    CHECK(find("été[a-c]", "ÉTÉB étéc", {.matchCase = false}) == "0-6 7-13");
    CHECK(find("[^a]", "Aab", {.matchCase = false}) == "2-3");
    CHECK(find("ς", "Σσς", {.matchCase = false}) == "0-2 2-4 4-6");
    CHECK(find("a(?i)b", "aB AB") == "0-2");
    CHECK(find("(?i:a)b", "Ab AB") == "0-2");
    CHECK(find("((?i)a)b", "Ab AB") == "0-2"); // only in the group
    CHECK(find("(?-i)a", "Aa", {.matchCase = false}) == "1-2");
}

TEST_CASE("regex: lines, whichever way they end")
{
    // Only with \n a match goes on in the next line.
    CHECK(find("a\\s+b", "a\n b a b") == "5-8");
    CHECK(find("a\\n\\s*b", "a\n b") == "0-4");
    CHECK(find("[^b]+", "a\nab") == "0-1 2-3");
    CHECK(find("[^b\\n]+", "a\r\nab") == "0-1 3-4");
    CHECK(find("(?s)a.b", "a\nb") == "0-3");
    CHECK(find("a.", "a\r\na") == "");
    CHECK(find("a$", "a\r\na\r\n") == "0-1 3-4");
    CHECK(find("^", "a\r\nb") == "0-0 3-3");
    CHECK(find("$", "a\r\nb") == "1-1 4-4"); // not once more before the \n
    CHECK(find("a\\nb", "a\r\nb a\nb") == "0-4 5-8");
    CHECK(find("\\n", "\r\n\n") == "0-2 2-3");
    CHECK(find("x*", "\r\n") == "0-0 2-2"); // nothing gets in between
}

TEST_CASE("regex: characters are whole")
{
    CHECK(find(".", "é😀") == "0-2 2-6");
    CHECK(find("", "é") == "0-0 2-2");
    CHECK(find("[à-ü]", "é") == "0-2");
    CHECK(find("[ࠀ-😀]", "éẤ😀😁") == "2-5 5-9");
    CHECK(find(".", "a\xFF\xC3z") == "0-1 3-4"); // what isn't valid never matches
}

TEST_CASE("regex: groups")
{
    CHECK(groups("(a+)(b)?", "aac") == "aa aa -");
    CHECK(groups("((a)|b)+", "ab") == "ab b a");
    CHECK(groups("(\\w+)\\s(\\w+)", "- ab cd") == "ab cd ab cd");
    CHECK(groups("(a*?)(a*)", "aaa") == "aaa  aaa");
    CHECK(groups("x(?:a|(b))\\b", "xb") == "xb b");
    Result<Regex> regex = Regex::compile("(a)(?<second>b)(?P<third>c)", {});
    REQUIRE(regex);
    CHECK(regex->groupCount() == 3);
    CHECK(regex->groupNamed("second") == 2);
    CHECK(regex->groupNamed("third") == 3);
    CHECK(!regex->groupNamed(""));
    CHECK(!regex->groupNamed("fourth"));
}

TEST_CASE("regex: what's wrong with a pattern")
{
    CHECK(find("a(b", "") == "a ( isn't closed");
    CHECK(find("a)b", "") == "there's a ) without a (");
    CHECK(find("[a", "") == "a [ isn't closed");
    CHECK(find("[]", "") == "a [ isn't closed");
    CHECK(find("a\\", "") == "there's nothing after the \\");
    CHECK(find("*a", "") == "there's nothing for * to repeat");
    CHECK(find("(+)", "") == "there's nothing for + to repeat");
    CHECK(find("a**", "") == "* comes after another repeat");
    CHECK(find("a{3,2}", "") == "{3,2} is the wrong way round");
    CHECK(find("a{1001}", "") == "{1001} is too many: at most 1000");
    CHECK(find("((a{1000}){1000}){1000}", "") == "it repeats too much");
    CHECK(find("[z-a]", "") == "z-a isn't a range");
    CHECK(find("[a-\\d]", "") == "a-\\d isn't a range");
    CHECK(find("[[:alpha:]]", "") == "names like [:alpha:] aren't supported");
    CHECK(find("(a)\\1", "") == "\\1, for what a group matched, isn't supported");
    CHECK(find("\\q", "") == "\\q isn't supported");
    CHECK(find("\\xg1", "") == "a character's number is written as \\x41, \\u0041 or \\x{41}");
    CHECK(find("\\x{110000}", "") == "a character's number is written as \\x41, \\u0041 or \\x{41}");
    for (const char* look : {"(?=a)", "(?!a)", "(?<=a)", "(?<!a)"})
    {
        CHECK(find(look, "") == "looking ahead or behind, as with (?=, isn't supported");
    }
    CHECK(find("(?<1>a)", "") == "a group's name has letters, digits and _, and > after it");
    CHECK(find("(?<a>a)(?<a>a)", "") == "there are two groups called a");
    CHECK(find("(?m)a", "") == "after (? there can be :, <name> or the flags i and s");
    CHECK(find(std::string(300, '('), "") == "there are too many groups in each other");
    CHECK(find("(?", "") != "");
}

TEST_CASE("regex: patterns that take others forever")
{
    std::string text(20'000, 'a');
    CHECK(find("(a+a+)+b", text) == "");
    CHECK(find("(a|a?)*c", text) == "");
    CHECK(find("(a?){50}a{50}$", text.substr(0, 50)) == "0-50");
}

TEST_CASE("regex: with more states than the table has room for")
{
    // Which of the last 14 bytes were an a: 16,000 states and more.
    std::minstd_rand random(1);
    std::string text;
    for (int i = 0; i < 100'000; ++i)
    {
        text += random() % 2 == 0 ? 'a' : 'b';
    }
    std::string expected;
    for (size_t at = 0; at + 15 <= text.size();)
    {
        bool isMatch = text[at] == 'a' && text[at + 14] == 'a';
        expected += isMatch ? (expected.empty() ? "" : " ") + std::to_string(at) + "-" + std::to_string(at + 15) : "";
        at += isMatch ? 15 : 1;
    }
    CHECK(find("a.{13}a", text) == expected);
    CHECK(find("(a|b)*a(a|b){13}c", text) == "");
}

TEST_CASE("regex: escaping")
{
    std::string_view all = "a.b*c?(d)[e]{2}|^$+\\ é-";
    CHECK(find(regexEscaped(all), all) == "0-" + std::to_string(all.size()));
}

namespace {

std::string matchAt(std::vector<std::string> patterns, std::string_view text, size_t offset)
{
    std::vector<Regex> compiled;
    for (const std::string& pattern : patterns)
    {
        compiled.push_back(*Regex::compile(pattern, {}));
    }
    std::optional<RegexSet::Match> match = RegexSet(compiled).matchAt(text, offset);
    return match ? std::to_string(match->pattern) + " to " + std::to_string(match->end) : "";
}

} // namespace

TEST_CASE("regex: which of several matches at a place")
{
    CHECK(matchAt({"b", "a", "ab"}, "ab", 0) == "1 to 1"); // the first of them, not the longest
    CHECK(matchAt({"b", "ab", "a"}, "ab", 0) == "1 to 2");
    CHECK(matchAt({"b", "ab", "a"}, "xab", 0) == "");
    CHECK(matchAt({"b", "ab", "a"}, "xab", 2) == "0 to 3");
    CHECK(matchAt({"\\bb", "\\w"}, "ab", 1) == "1 to 2"); // it sees what's before
    CHECK(matchAt({"abc", "a+"}, "aab", 0) == "1 to 2");
    CHECK(matchAt({"x", "$"}, "ab", 2) == "1 to 2");
    CHECK(matchAt({"(a|b)+?c", ".*"}, "abbcc", 0) == "0 to 4");
    std::vector<std::string> many(RegexSet::mostPatterns - 1, "x");
    many.push_back("a");
    CHECK(matchAt(many, "a", 0) == "2047 to 1");

    std::vector<Regex> two = {*Regex::compile("\\d+", {}), *Regex::compile("\\bé", {})};
    RegexSet set(two);
    CHECK(set.neverAt('a'));
    CHECK(set.neverAt(0xA9));
    CHECK(!set.neverAt('7'));
    CHECK(!set.neverAt(0xC3));
}
