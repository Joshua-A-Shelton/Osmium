// What changed between two versions of a text.

#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "editor/TextDiff.h"

#include <format>
#include <random>
#include <string>

using namespace osmium::editor;

namespace {

std::string show(const std::vector<Replacement>& replacements)
{
    std::string out;
    for (const Replacement& each : replacements)
    {
        out += std::format("{}-{}:{};", each.start, each.end, each.text);
    }
    return out;
}

std::string applied(std::string text, const std::vector<Replacement>& replacements)
{
    for (auto each = replacements.rbegin(); each != replacements.rend(); ++each)
    {
        text.replace(each->start, each->end - each->start, each->text);
    }
    return text;
}

} // namespace

TEST_CASE("diff: only the lines that differ are replaced")
{
    CHECK(show(differences("a\nb\nc\n", "a\nb\nc\n")).empty());
    CHECK(show(differences("a\nb\nc\n", "a\nX\nc\n")) == "2-4:X\n;");
    CHECK(show(differences("a\nb\nc\nd\ne\n", "1\na\nb\nc\ne\n")) == "0-0:1\n;6-8:;"); // two places
    CHECK(show(differences("", "a")) == "0-0:a;");
    CHECK(show(differences("a\nb", "")) == "0-3:;");
    CHECK(show(differences("a\nb", "a\nb\n")) == "2-3:b\n;"); // the last line got a break
    CHECK(show(differences("a\nab\n", "a\ncab\n")) == "2-5:cab\n;"); // whole lines
}

TEST_CASE("diff: with too many changes, everything between them is one")
{
    CHECK(show(differences("0\na\nb\nc\n9\n", "0\nx\nb\ny\n9\n", 3)) == "2-8:x\nb\ny\n;");
    CHECK(differences("0\na\nb\nc\n9\n", "0\nx\nb\ny\n9\n", 4).size() == 2);
}

TEST_CASE("diff: the replacements always lead to the new text")
{
    std::mt19937 random(1);
    auto text = [&] {
        std::string out;
        for (size_t i = random() % 12; i > 0; --i)
        {
            out += "ab\n\n"[random() % 4];
        }
        return out;
    };
    for (int i = 0; i < 20000; ++i)
    {
        std::string before = text();
        std::string after = text();
        size_t most = random() % 2 == 0 ? 1000 : random() % 5;
        std::string result = applied(before, differences(before, after, most));
        if (result != after)
        {
            CAPTURE(before);
            CAPTURE(after);
            CHECK(result == after);
        }
    }
}
