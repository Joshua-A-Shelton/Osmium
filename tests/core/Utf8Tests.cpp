#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "core/Utf8.h"

#include <string>
#include <vector>

namespace {

std::u32string decodeAll(std::string_view text)
{
    std::u32string out;
    size_t offset = 0;
    while (offset < text.size())
    {
        out += osmium::decodeUtf8(text, offset);
    }
    return out;
}

} // namespace

TEST_CASE("utf8: valid text decodes to its characters")
{
    CHECK(decodeAll("a\xC3\xA9\xE2\x86\x92\xF0\x9F\x98\x80") == U"aé→\U0001F600"); // a é → 😀
}

TEST_CASE("utf8: invalid bytes become U+FFFD one byte at a time")
{
    constexpr char32_t bad = osmium::replacementCharacter;
    CHECK(decodeAll("\x80") == std::u32string(1, bad));               // stray continuation
    CHECK(decodeAll("\xC3") == std::u32string(1, bad));               // truncated at the end
    CHECK(decodeAll("\xE2\x86x") == std::u32string{bad, bad, U'x'});  // truncated mid-text
    CHECK(decodeAll("\xC0\xAF") == std::u32string{bad, bad});         // overlong '/'
    CHECK(decodeAll("\xED\xA0\x80") == std::u32string(1, bad));       // a surrogate is one
    CHECK(decodeAll("\xF4\x90\x80\x80") == std::u32string(4, bad));   // past U+10FFFF
    CHECK(decodeAll("\xFF") == std::u32string(1, bad));
}

TEST_CASE("utf8: every character survives encoding and decoding")
{
    size_t wrong = 0;
    for (char32_t c = 0; c <= 0x10FFFF; ++c)
    {
        if (c >= 0xD800 && c < 0xE000)
        {
            continue; // surrogates aren't characters
        }
        std::string text;
        osmium::appendUtf8(text, c);
        size_t offset = 0;
        wrong += osmium::decodeUtf8(text, offset) != c || offset != text.size();
    }
    CHECK(wrong == 0);
}
