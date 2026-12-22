#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "buffer/Rope.h"

#include <algorithm>
#include <random>
#include <string>
#include <thread>
#include <vector>

using osmium::buffer::Rope;

namespace {

// Text with everything the rope must keep whole: multi-byte UTF-8 (2, 3
// and 4 bytes), CRLF and LF line breaks, and lines of many lengths.
std::string sampleText(size_t bytes, uint32_t seed)
{
    const char* pieces[] = {"int x = 0;", "\n", "\r\n", "é", "→", "😀", "    ", "λ(x)", "abc", "\n\n", "{}"};
    std::mt19937 random(seed);
    std::uniform_int_distribution<size_t> pick(0, std::size(pieces) - 1);
    std::string text;
    while (text.size() < bytes)
    {
        text += pieces[pick(random)];
    }
    return text;
}

// The same queries, answered directly from a std::string.
size_t modelLineStart(const std::string& text, size_t line)
{
    size_t offset = 0;
    for (size_t i = 0; i < line; ++i)
    {
        size_t newline = text.find('\n', offset);
        if (newline == std::string::npos)
        {
            return text.size();
        }
        offset = newline + 1;
    }
    return offset;
}

size_t modelLineOf(const std::string& text, size_t offset)
{
    return static_cast<size_t>(std::count(text.begin(), text.begin() + static_cast<ptrdiff_t>(offset), '\n'));
}

void checkMatches(const Rope& rope, const std::string& model, std::mt19937& random)
{
    REQUIRE(rope.checkInvariants() == "");
    REQUIRE(rope.size() == model.size());
    REQUIRE(rope.lineCount() == static_cast<size_t>(std::count(model.begin(), model.end(), '\n')) + 1);
    REQUIRE(rope.text() == model);
    std::uniform_int_distribution<size_t> lines(0, rope.lineCount());
    std::uniform_int_distribution<size_t> offsets(0, model.size());
    for (int i = 0; i < 8; ++i)
    {
        size_t line = lines(random);
        CHECK(rope.lineStart(line) == modelLineStart(model, line));
        size_t offset = offsets(random);
        CHECK(rope.lineOf(offset) == modelLineOf(model, offset));
        size_t end = std::min(model.size(), offset + 2000);
        CHECK(rope.text(offset, end) == model.substr(offset, end - offset));
    }
}

} // namespace

TEST_CASE("rope: empty text has one empty line")
{
    Rope rope;
    CHECK(rope.size() == 0);
    CHECK(rope.lineCount() == 1);
    CHECK(rope.lineStart(0) == 0);
    CHECK(rope.lineEnd(0) == 0);
    CHECK(rope.lineOf(5) == 0);
    CHECK(rope.text() == "");
    CHECK(rope.depth() == 0);
    CHECK(rope.checkInvariants() == "");
}

TEST_CASE("rope: lines of a small text")
{
    Rope rope("one\r\ntwo\n\nlast");
    CHECK(rope.lineCount() == 4);
    CHECK(rope.lineStart(1) == 5);
    CHECK(rope.lineEnd(0) == 4); // the '\n' of the CRLF
    CHECK(rope.text(rope.lineStart(1), rope.lineEnd(1)) == "two");
    CHECK(rope.lineStart(2) == rope.lineEnd(2)); // empty line
    CHECK(rope.text(rope.lineStart(3), rope.lineEnd(3)) == "last");
    CHECK(rope.lineStart(99) == rope.size());
    CHECK(rope.lineOf(4) == 0);
    CHECK(rope.lineOf(5) == 1);
    CHECK(rope.lineOf(rope.size()) == 3);
    CHECK(Rope("ends\n").lineCount() == 2);
}

TEST_CASE("rope: a large text is built balanced, and read back whole")
{
    std::string text = sampleText(3'000'000, 1);
    Rope rope(text);
    CHECK(rope.checkInvariants() == "");
    CHECK(rope.text() == text);
    // 3 MB in ~1 KB leaves is ~3000 leaves: 16-way branching needs 3-4
    // levels above them.
    CHECK(rope.depth() >= 4);
    CHECK(rope.depth() <= 5);
    Rope::MemoryUse use = rope.memoryUse();
    CHECK(use.bytes < text.size() * 105 / 100); // text plus under 5%
    std::mt19937 random(2);
    checkMatches(rope, text, random);
}

TEST_CASE("rope: random edits match a plain string, and every version keeps its text")
{
    std::mt19937 random(3);
    std::string model = sampleText(40'000, 4);
    Rope rope(model);
    std::vector<std::pair<Rope, std::string>> versions;
    for (int step = 0; step < 3000; ++step)
    {
        std::uniform_int_distribution<size_t> offsets(0, model.size());
        size_t start = offsets(random);
        size_t end = start;
        int kind = std::uniform_int_distribution<int>(0, 9)(random);
        std::string insert;
        if (kind < 4) // typing: a little text
        {
            insert = sampleText(std::uniform_int_distribution<size_t>(1, 8)(random), random());
        }
        else if (kind < 7) // deleting a little or a lot
        {
            end = std::min(model.size(), start + std::uniform_int_distribution<size_t>(1, kind == 6 ? 20'000 : 30)(random));
        }
        else if (kind < 9) // replacing
        {
            end = std::min(model.size(), start + std::uniform_int_distribution<size_t>(0, 3000)(random));
            insert = sampleText(std::uniform_int_distribution<size_t>(0, 3000)(random), random());
        }
        else // pasting something big
        {
            insert = sampleText(std::uniform_int_distribution<size_t>(5000, 50'000)(random), random());
        }
        // Keep edits on character boundaries, as the editor will.
        auto toBoundary = [&](size_t& offset) {
            while (offset < model.size() && (static_cast<uint8_t>(model[offset]) & 0xC0) == 0x80)
            {
                ++offset;
            }
        };
        toBoundary(start);
        end = std::max(end, start);
        toBoundary(end);

        rope = rope.replaced(start, end, insert);
        model.replace(start, end - start, insert);
        if (model.size() > 200'000) // keep the test quick
        {
            rope = rope.erased(100'000, model.size());
            model.erase(100'000);
        }
        if (step % 50 == 0)
        {
            checkMatches(rope, model, random);
            versions.emplace_back(rope, model);
        }
    }
    checkMatches(rope, model, random);
    for (const auto& [old, text] : versions)
    {
        CHECK(old.text() == text);
        CHECK(old.checkInvariants() == "");
    }
}

TEST_CASE("rope: deleting everything, and edits at the ends")
{
    std::string text = sampleText(100'000, 5);
    Rope rope(text);
    CHECK(rope.erased(0, rope.size()).size() == 0);
    CHECK(rope.erased(0, rope.size()).checkInvariants() == "");
    Rope grown = Rope().inserted(0, "a").inserted(1, "b").inserted(0, "c");
    CHECK(grown.text() == "cab");
    Rope ends = rope.inserted(0, "<").inserted(rope.size() + 1, ">");
    CHECK(ends.checkInvariants() == "");
    CHECK(ends.text() == "<" + text + ">");
    CHECK(rope.erased(10, 5).text() == text); // empty range: nothing happens
    CHECK(rope.erased(rope.size() - 1, rope.size() + 100).text() == text.substr(0, text.size() - 1)); // clamped
}

TEST_CASE("rope: other threads read their snapshot while edits go on")
{
    std::string text = sampleText(500'000, 6);
    Rope rope(text);
    std::vector<std::thread> readers;
    std::vector<int> matched(4, 0);
    for (size_t r = 0; r < matched.size(); ++r)
    {
        // Each thread gets its own copy of the Rope (a snapshot).
        readers.emplace_back([snapshot = rope, &text, &matched, r] {
            for (int i = 0; i < 20; ++i)
            {
                matched[r] += snapshot.text() == text ? 1 : 0;
            }
        });
    }
    // Meanwhile: edit, which shares (and later releases) the same nodes.
    for (int i = 0; i < 2000; ++i)
    {
        rope = rope.inserted(static_cast<size_t>(i) * 97 % rope.size(), "xyz").erased(1000, 1100);
    }
    for (std::thread& reader : readers)
    {
        reader.join();
    }
    for (int count : matched)
    {
        CHECK(count == 20);
    }
    CHECK(rope.checkInvariants() == "");
}
