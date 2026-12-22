#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "core/File.h"
#include "text/Font.h"

#include <cstddef>
#include <cstdint>
#include <random>
#include <vector>

using namespace osmium;
using namespace osmium::text;

namespace {

const char* regularPath = OSMIUM_ASSETS_DIR "/fonts/JetBrainsMono-Regular.ttf";

Font loadRegular()
{
    Result<Font> font = Font::loadFile(regularPath);
    REQUIRE_MESSAGE(font.has_value(), (font ? "" : font.error().message));
    return std::move(*font);
}

// Every contour must be closed and connected: each segment starts where the
// previous one ended, and the last ends where the first began.
void checkContoursClosed(const Outline& outline)
{
    for (const Contour& contour : outline.contours)
    {
        REQUIRE_FALSE(contour.segments.empty());
        for (size_t i = 1; i < contour.segments.size(); ++i)
        {
            CHECK(contour.segments[i].from == contour.segments[i - 1].to);
        }
        CHECK(contour.segments.back().to == contour.segments.front().from);
    }
}

} // namespace

TEST_CASE("JetBrains Mono loads with the expected metrics")
{
    Font font = loadRegular();
    CHECK(font.metrics().unitsPerEm == 1000);
    CHECK(font.metrics().ascender > 0);
    CHECK(font.metrics().descender < 0);
    CHECK(font.glyphCount() > 100);
}

TEST_CASE("characters map to glyphs, and missing ones to .notdef")
{
    Font font = loadRegular();
    CHECK(font.glyphFor(U'A') != 0);
    CHECK(font.glyphFor(U'a') != 0);
    CHECK(font.glyphFor(U'{') != 0);
    CHECK(font.glyphFor(U'A') != font.glyphFor(U'B'));
    CHECK(font.glyphFor(U'\U0010FFFF') == 0); // the last code point: certainly not in the font
}

TEST_CASE("a monospaced font gives every character the same advance")
{
    Font font = loadRegular();
    uint16_t advance = font.glyphMetrics(font.glyphFor(U'M')).advanceWidth;
    CHECK(advance == 600);
    for (char32_t c : U"il1WM@_ {}")
    {
        if (c != 0)
        {
            CAPTURE(static_cast<uint32_t>(c));
            CHECK(font.glyphMetrics(font.glyphFor(c)).advanceWidth == advance);
        }
    }
}

TEST_CASE("outlines: 'O' has an outer contour and a hole")
{
    Font font = loadRegular();
    Result<Outline> outline = font.glyphOutline(font.glyphFor(U'O'));
    REQUIRE(outline.has_value());
    CHECK(outline->contours.size() == 2);
    checkContoursClosed(*outline);
    // The letter sits on the baseline and fits inside its advance.
    CHECK(outline->bounds.yMin < 0.0f + 20.0f);
    CHECK(outline->bounds.xMin >= 0.0f);
    CHECK(outline->bounds.xMax <= 600.0f);
}

TEST_CASE("outlines: space has none")
{
    Font font = loadRegular();
    Result<Outline> outline = font.glyphOutline(font.glyphFor(U' '));
    REQUIRE(outline.has_value());
    CHECK(outline->contours.empty());
}

TEST_CASE("outlines: every glyph in the font decodes into closed contours")
{
    // Covers composite glyphs too (accented letters are usually built from
    // a base letter and an accent).
    Font font = loadRegular();
    for (uint32_t glyph = 0; glyph < font.glyphCount(); ++glyph)
    {
        CAPTURE(glyph);
        Result<Outline> outline = font.glyphOutline(static_cast<GlyphId>(glyph));
        REQUIRE_MESSAGE(outline.has_value(), (outline ? "" : outline.error().message));
        checkContoursClosed(*outline);
    }
}

TEST_CASE("outlines: an accented letter includes its base letter and its accent")
{
    Font font = loadRegular();
    Result<Outline> e = font.glyphOutline(font.glyphFor(U'e'));
    Result<Outline> eAcute = font.glyphOutline(font.glyphFor(U'é'));
    REQUIRE(e.has_value());
    REQUIRE(eAcute.has_value());
    CHECK(eAcute->contours.size() > e->contours.size());
    CHECK(eAcute->bounds.yMax > e->bounds.yMax); // the accent sits above the e
}

TEST_CASE("broken fonts are refused with an error, not a crash")
{
    SUBCASE("empty file")
    {
        CHECK_FALSE(Font::load({}).has_value());
    }
    SUBCASE("CFF fonts are unsupported")
    {
        std::vector<std::byte> otto = {std::byte{'O'}, std::byte{'T'}, std::byte{'T'}, std::byte{'O'},
                                       std::byte{0},   std::byte{0},   std::byte{0},   std::byte{0},
                                       std::byte{0},   std::byte{0},   std::byte{0},   std::byte{0}};
        Result<Font> font = Font::load(otto);
        REQUIRE_FALSE(font.has_value());
        CHECK(font.error().code == ErrorCode::Unsupported);
    }
    SUBCASE("truncated file")
    {
        Result<std::vector<std::byte>> bytes = readFile(regularPath);
        REQUIRE(bytes.has_value());
        bytes->resize(bytes->size() / 2); // cuts off tables near the end
        CHECK_FALSE(Font::load(*bytes).has_value());
    }
}

namespace {

// --- A tiny font, built byte by byte -----------------------------------------
// Just enough of a TrueType file for Font::load to accept it, so tests can
// make fonts no real font would be: here, one that fans out.

void put16(std::vector<std::byte>& out, uint32_t value)
{
    out.push_back(static_cast<std::byte>(value >> 8));
    out.push_back(static_cast<std::byte>(value));
}

void put32(std::vector<std::byte>& out, uint32_t value)
{
    put16(out, value >> 16);
    put16(out, value);
}

struct Table
{
    const char* tag;
    std::vector<std::byte> data;
};

std::vector<std::byte> buildFont(const std::vector<std::vector<std::byte>>& glyphs)
{
    uint16_t glyphCount = static_cast<uint16_t>(glyphs.size());
    std::vector<Table> tables;

    std::vector<std::byte> head(54);
    head[18] = std::byte{0x03}; // unitsPerEm = 1000 (0x03E8)
    head[19] = std::byte{0xE8};
    head[51] = std::byte{1}; // indexToLocFormat = 1: long loca offsets
    tables.push_back({"head", head});

    std::vector<std::byte> hhea(36);
    hhea[34] = static_cast<std::byte>(glyphCount >> 8); // numberOfHMetrics: every glyph
    hhea[35] = static_cast<std::byte>(glyphCount);
    tables.push_back({"hhea", hhea});

    std::vector<std::byte> maxp;
    put32(maxp, 0x00005000); // version 0.5: just the glyph count
    put16(maxp, glyphCount);
    tables.push_back({"maxp", maxp});

    tables.push_back({"hmtx", std::vector<std::byte>(size_t{glyphCount} * 4)});

    std::vector<std::byte> glyf;
    std::vector<std::byte> loca;
    for (const std::vector<std::byte>& glyph : glyphs)
    {
        put32(loca, static_cast<uint32_t>(glyf.size()));
        glyf.insert(glyf.end(), glyph.begin(), glyph.end());
    }
    put32(loca, static_cast<uint32_t>(glyf.size()));
    tables.push_back({"loca", loca});
    tables.push_back({"glyf", glyf});

    // cmap: one format 4 subtable holding only the required final segment
    // (0xFFFF), i.e. no characters mapped. Enough for load() to accept it.
    std::vector<std::byte> cmap;
    put16(cmap, 0); // version
    put16(cmap, 1); // one subtable
    put16(cmap, 3); // platform: Windows
    put16(cmap, 1); // encoding: Unicode BMP
    put32(cmap, 12);
    for (uint32_t value : {4u, 24u, 0u, 2u, 2u, 0u, 0u, 0xFFFFu, 0u, 0xFFFFu, 1u, 0u})
    {
        put16(cmap, value); // format, length, language, segCountX2, 3 x search, endCode, pad, startCode, idDelta, idRangeOffset
    }
    tables.push_back({"cmap", cmap});

    // The table directory, then each table, 4-byte aligned.
    std::vector<std::byte> font;
    put32(font, 0x00010000);
    put16(font, static_cast<uint16_t>(tables.size()));
    put16(font, 0);
    put16(font, 0);
    put16(font, 0);
    size_t offset = 12 + tables.size() * 16;
    for (const Table& table : tables)
    {
        for (int i = 0; i < 4; ++i)
        {
            font.push_back(static_cast<std::byte>(table.tag[i]));
        }
        put32(font, 0); // checksum: not checked by Osmium
        put32(font, static_cast<uint32_t>(offset));
        put32(font, static_cast<uint32_t>(table.data.size()));
        offset += (table.data.size() + 3) / 4 * 4;
    }
    for (const Table& table : tables)
    {
        font.insert(font.end(), table.data.begin(), table.data.end());
        font.resize((font.size() + 3) / 4 * 4);
    }
    return font;
}

// A triangle: one contour, three on-curve points with 16-bit coordinates.
std::vector<std::byte> triangleGlyph()
{
    std::vector<std::byte> glyph;
    put16(glyph, 1); // one contour
    for (int i = 0; i < 4; ++i)
    {
        put16(glyph, 0); // bounding box (ignored)
    }
    put16(glyph, 2); // the contour ends at point 2
    put16(glyph, 0); // no instructions
    for (int i = 0; i < 3; ++i)
    {
        glyph.push_back(std::byte{0x01}); // on curve, x and y as 16-bit deltas
    }
    for (uint32_t x : {0u, 100u, 0xFFCEu}) // 0, +100, -50
    {
        put16(glyph, x);
    }
    for (uint32_t y : {0u, 0u, 100u})
    {
        put16(glyph, y);
    }
    return glyph;
}

// A composite glyph that places `component` `count` times.
std::vector<std::byte> compositeGlyph(GlyphId component, int count)
{
    std::vector<std::byte> glyph;
    put16(glyph, 0xFFFF); // contour count -1: composite
    for (int i = 0; i < 4; ++i)
    {
        put16(glyph, 0);
    }
    for (int i = 0; i < count; ++i)
    {
        bool last = i == count - 1;
        put16(glyph, 0x0001 | 0x0002 | (last ? 0 : 0x0020)); // 16-bit x/y offsets; more components follow
        put16(glyph, component);
        put16(glyph, 0); // x offset
        put16(glyph, 0); // y offset
    }
    return glyph;
}

} // namespace

TEST_CASE("the hand-built test font works for a normal composite")
{
    // Glyph 1 places the triangle (glyph 0) twice: 2 contours.
    Result<Font> font = Font::load(buildFont({triangleGlyph(), compositeGlyph(0, 2)}));
    REQUIRE_MESSAGE(font.has_value(), (font ? "" : font.error().message));
    Result<Outline> outline = font->glyphOutline(1);
    REQUIRE(outline.has_value());
    CHECK(outline->contours.size() == 2);
    checkContoursClosed(*outline);
}

TEST_CASE("composite glyphs that fan out are refused quickly")
{
    // Glyph 0 is a triangle; glyph i places glyph i-1 a hundred times. Glyph
    // 8 would take 100^8 decodes without the decode budget, i.e. this test
    // would never finish.
    std::vector<std::vector<std::byte>> glyphs = {triangleGlyph()};
    for (GlyphId i = 1; i <= 8; ++i)
    {
        glyphs.push_back(compositeGlyph(static_cast<GlyphId>(i - 1), 100));
    }
    Result<Font> font = Font::load(buildFont(glyphs));
    REQUIRE(font.has_value());

    Result<Outline> outline = font->glyphOutline(8);
    REQUIRE_FALSE(outline.has_value());
    CHECK(outline.error().code == ErrorCode::InvalidData);

    // One level is 100 components and 300 points: well within the budget.
    CHECK(font->glyphOutline(1).has_value());
}

TEST_CASE("randomly corrupted fonts never crash the reader")
{
    // A cheap fuzz test: flip random bytes, then load the font and decode
    // every ASCII glyph. Any result is fine (most corruptions are harmless,
    // some give errors); reading out of bounds or crashing is not. Run it
    // under AddressSanitizer to catch out-of-bounds reads that don't crash.
    Result<std::vector<std::byte>> original = readFile(regularPath);
    REQUIRE(original.has_value());

    std::mt19937 random(12345); // fixed seed: the same corruptions every run
    std::uniform_int_distribution<size_t> position(0, original->size() - 1);
    std::uniform_int_distribution<int> value(0, 255);
    for (int round = 0; round < 200; ++round)
    {
        std::vector<std::byte> bytes = *original;
        for (int flip = 0; flip < 64; ++flip)
        {
            bytes[position(random)] = static_cast<std::byte>(value(random));
        }
        Result<Font> font = Font::load(std::move(bytes));
        if (!font)
        {
            continue;
        }
        for (char32_t c = 0x20; c < 0x7F; ++c)
        {
            (void)font->glyphMetrics(font->glyphFor(c));
            (void)font->glyphOutline(font->glyphFor(c));
        }
    }
}
