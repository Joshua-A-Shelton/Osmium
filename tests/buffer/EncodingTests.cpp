#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "buffer/Encoding.h"
#include "buffer/Rope.h"
#include "core/Utf8.h"

#include <random>
#include <string>
#include <string_view>
#include <vector>

using namespace osmium::buffer;
using namespace std::string_view_literals;

namespace {

std::string decoded(std::string_view bytes)
{
    std::string converted;
    return std::string(decode(bytes, encodingOf(bytes), converted));
}

std::string encoded(std::string_view text, Encoding encoding)
{
    std::string_view pieces[] = {text};
    std::string converted;
    std::string out;
    for (std::string_view piece : encode(pieces, encoding, converted))
    {
        out += piece;
    }
    return out;
}

bool converts(std::string_view text, Encoding from, Encoding to)
{
    std::string_view pieces[] = {text};
    return canConvert(pieces, from, to);
}

} // namespace

TEST_CASE("encoding: told by the byte order mark")
{
    CHECK(encodingOf("") == Encoding::Utf8);
    CHECK(encodingOf("abc") == Encoding::Utf8);
    CHECK(encodingOf("a\0b\0"sv) == Encoding::Utf8); // no guessing
    CHECK(encodingOf("\xEF\xBB\xBF") == Encoding::Utf8Bom);
    CHECK(encodingOf("\xFF\xFE") == Encoding::Utf16Le);
    CHECK(encodingOf("\xFF\xFE" "a\0"sv) == Encoding::Utf16Le);
    CHECK(encodingOf("\xFE\xFF\0a"sv) == Encoding::Utf16Be);
    CHECK(encodingOf("\xFE\xFF\0"sv) == Encoding::Utf8); // half a character is missing
    CHECK(encodingOf("\xFF\xFE\0\0a\0\0\0"sv) == Encoding::Utf8); // UTF-32
    for (Encoding encoding : allEncodings)
    {
        CHECK(encodingNamed(encodingName(encoding)) == encoding);
    }
    CHECK(!encodingNamed("Latin-1"));
}

TEST_CASE("encoding: text in each of them")
{
    std::string text = "a\xC3\xA9\r\n\xE2\x86\x92\xF0\x9F\x98\x80"; // a é → 😀
    CHECK(encoded(text, Encoding::Utf8) == text);
    CHECK(encoded(text, Encoding::Utf8Bom) == "\xEF\xBB\xBF" + text);
    CHECK(encoded(text, Encoding::Utf16Le) == "\xFF\xFE" "a\0\xE9\0\r\0\n\0\x92\x21\x3D\xD8\x00\xDE"sv);
    CHECK(encoded(text, Encoding::Utf16Be) == "\xFE\xFF\0a\0\xE9\0\r\0\n\x21\x92\xD8\x3D\xDE\x00"sv);
    for (Encoding encoding : allEncodings)
    {
        CHECK(encodingOf(encoded(text, encoding)) == encoding);
        CHECK(decoded(encoded(text, encoding)) == text);
        CHECK(decoded(encoded("", encoding)).empty());
    }
}

TEST_CASE("encoding: any UTF-16 comes back as the same bytes, damaged or not")
{
    std::mt19937 random(1);
    for (int run = 0; run < 2000; ++run)
    {
        std::string bytes = run % 2 ? "\xFF\xFE" : "\xFE\xFF";
        for (size_t left = random() % 40; left > 0; --left)
        {
            // Mostly halves of pairs, in any order.
            unsigned unit = random() % 4 ? 0xD800 + random() % 0x800 : random() % 0x10000;
            bytes += static_cast<char>(run % 2 ? unit & 0xFF : unit >> 8);
            bytes += static_cast<char>(run % 2 ? unit >> 8 : unit & 0xFF);
        }
        if (encodingOf(bytes) == Encoding::Utf8)
        {
            continue; // it happens to look like UTF-32
        }
        REQUIRE(encoded(decoded(bytes), encodingOf(bytes)) == bytes);
    }
    std::string half = decoded("\xFF\xFE\x00\xD8x\0"sv);
    size_t offset = 0;
    CHECK(osmium::decodeUtf8(half, offset) == osmium::replacementCharacter);
    CHECK(offset == 3); // one character
}

TEST_CASE("encoding: a large text in a rope's pieces")
{
    std::string text;
    for (int i = 0; i < 20000; ++i)
    {
        text += i % 3 ? "x\xE2\x86\x92" : "\xF0\x9F\x98\x80\r\n";
    }
    Rope rope(text);
    std::vector<std::string_view> pieces = rope.chunks(0, rope.size());
    REQUIRE(pieces.size() > 1);
    std::string converted;
    std::vector<std::string_view> bytes = encode(pieces, Encoding::Utf16Be, converted);
    REQUIRE(bytes.size() == 1);
    CHECK(decoded(bytes[0]) == text);
}

TEST_CASE("encoding: changing it is refused if something would be lost")
{
    CHECK(converts("a\xE2\x86\x92\xEF\xBF\xBD", Encoding::Utf8, Encoding::Utf16Le)); // U+FFFD itself is fine
    CHECK(!converts("a\xFF", Encoding::Utf8, Encoding::Utf16Le));
    CHECK(converts("a\xFF", Encoding::Utf8, Encoding::Utf8Bom));
    CHECK(!converts("\xED\xA0\x80", Encoding::Utf16Le, Encoding::Utf8)); // half a pair
    CHECK(converts("\xED\xA0\x80", Encoding::Utf16Le, Encoding::Utf16Be));
}
