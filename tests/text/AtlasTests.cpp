#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "text/CoverageRasterizer.h"
#include "text/GlyphAtlas.h"
#include "text/GlyphCache.h"
#include "text/SkylinePacker.h"

#include <cstdint>
#include <random>
#include <vector>

using namespace osmium;
using namespace osmium::text;

namespace {

const char* regularPath = OSMIUM_ASSETS_DIR "/fonts/JetBrainsMono-Regular.ttf";

bool overlaps(const PackedRect& a, const PackedRect& b)
{
    return a.x < b.x + b.width && b.x < a.x + a.width && a.y < b.y + b.height && b.y < a.y + a.height;
}

} // namespace

TEST_CASE("packer: equal squares tile the area exactly")
{
    SkylinePacker packer(100, 100);
    for (int i = 0; i < 16; ++i)
    {
        CHECK(packer.place(25, 25).has_value());
    }
    CHECK_FALSE(packer.place(25, 25).has_value()); // full
    CHECK_FALSE(packer.place(101, 1).has_value()); // could never fit
}

TEST_CASE("packer: mixed sizes never overlap, stay inside, and pack densely")
{
    // Glyph-like sizes: a few pixels to a few dozen, mostly taller than wide.
    std::mt19937 random(12345);
    std::uniform_int_distribution<uint32_t> widths(3, 24);
    std::uniform_int_distribution<uint32_t> heights(5, 34);
    SkylinePacker packer(512, 512);
    std::vector<PackedRect> placed;
    uint64_t area = 0;
    while (true)
    {
        std::optional<PackedRect> rect = packer.place(widths(random), heights(random));
        if (!rect)
        {
            break;
        }
        CHECK(rect->x + rect->width <= 512);
        CHECK(rect->y + rect->height <= 512);
        for (const PackedRect& other : placed)
        {
            REQUIRE_FALSE(overlaps(*rect, other));
        }
        placed.push_back(*rect);
        area += uint64_t{rect->width} * rect->height;
    }
    // The first failure ends the run, so this understates the real density.
    CHECK(static_cast<double>(area) / (512.0 * 512.0) > 0.8);
}

TEST_CASE("atlas: images are copied in with padding, and the changed region tracked")
{
    GlyphAtlas atlas(1, 64, 1);
    std::vector<uint8_t> image = {1, 2, 3, 4, 5, 6}; // 3 wide, 2 high
    Result<AtlasGlyph> glyph = atlas.add(3, 2, -1, 7, image);
    REQUIRE(glyph.has_value());
    CHECK(glyph->x == 1); // inside the padding
    CHECK(glyph->y == 1);
    CHECK(glyph->left == -1);
    CHECK(glyph->top == 7);
    std::span<const uint8_t> texels = atlas.pageTexels(0);
    CHECK(texels[1 * 64 + 1] == 1);
    CHECK(texels[1 * 64 + 3] == 3);
    CHECK(texels[2 * 64 + 1] == 4);
    CHECK(texels[0] == 0); // padding stays empty
    DirtyRegion dirty = atlas.dirtyRegion(0); // the glyph and its padding
    CHECK(dirty.x0 == 0);
    CHECK(dirty.y0 == 0);
    CHECK(dirty.x1 == 5);
    CHECK(dirty.y1 == 4);
    CHECK(atlas.usedTexels() == 5 * 4);
    atlas.clearDirty();
    CHECK(atlas.dirtyRegion(0).empty());
}

TEST_CASE("atlas: a full page makes a new one; oversized and malformed images are refused")
{
    GlyphAtlas atlas(4, 32, 1);
    std::vector<uint8_t> image(14 * 14 * 4, 9); // 16x16 with padding: 4 per page
    for (int i = 0; i < 4; ++i)
    {
        REQUIRE(atlas.add(14, 14, 0, 0, image).has_value());
    }
    CHECK(atlas.pageCount() == 1);
    Result<AtlasGlyph> fifth = atlas.add(14, 14, 0, 0, image);
    REQUIRE(fifth.has_value());
    CHECK(fifth->page == 1);
    CHECK(atlas.pageCount() == 2);

    std::vector<uint8_t> huge(31 * 31 * 4, 0);
    CHECK_FALSE(atlas.add(31, 31, 0, 0, huge).has_value()); // 33 with padding
    CHECK_FALSE(atlas.add(14, 14, 0, 0, std::span(image).first(10)).has_value());
}

TEST_CASE("coverage cache: generates once, and the atlas holds the rasterizer's image")
{
    Result<Font> font = Font::loadFile(regularPath);
    REQUIRE(font.has_value());
    CoverageGlyphCache cache(*font);
    GlyphId a = font->glyphFor(U'a');
    AtlasGlyph first = cache.glyph(a, 13.0f, 1);
    AtlasGlyph again = cache.glyph(a, 13.0f, 1);
    CHECK(first.x == again.x);
    CHECK(first.y == again.y);
    AtlasGlyph otherStep = cache.glyph(a, 13.0f, 2);
    CHECK((otherStep.x != first.x || otherStep.y != first.y)); // a separate image

    Result<Outline> outline = font->glyphOutline(a);
    REQUIRE(outline.has_value());
    Result<GlyphBitmap> bitmap = rasterizeCoverage(*outline, 13.0f / font->metrics().unitsPerEm, 0.25f);
    REQUIRE(bitmap.has_value());
    REQUIRE(first.width == bitmap->width);
    REQUIRE(first.height == bitmap->height);
    CHECK(first.left == bitmap->left);
    CHECK(first.top == bitmap->top);
    std::span<const uint8_t> page = cache.atlas().pageTexels(first.page);
    uint32_t size = cache.atlas().pageSize();
    for (uint32_t y = 0; y < bitmap->height; ++y)
    {
        for (uint32_t x = 0; x < bitmap->width; ++x)
        {
            CHECK(page[(first.y + y) * size + first.x + x] == bitmap->coverage[y * bitmap->width + x]);
        }
    }

    AtlasGlyph space = cache.glyph(font->glyphFor(U' '), 13.0f, 0);
    CHECK(space.width == 0);
}

TEST_CASE("coverage cache: a character's glyph is the same as by its id")
{
    Result<Font> font = Font::loadFile(regularPath);
    REQUIRE(font.has_value());
    CoverageGlyphCache cache(*font);
    for (float size : {13.0f, 20.0f, 13.0f}) // back to a size used before
    {
        for (char32_t c : {U'a', U'~', U'\u00e9'}) // the last isn't ASCII
        {
            for (uint32_t step = 0; step < subpixelSteps; ++step)
            {
                AtlasGlyph byCharacter = cache.characterGlyph(c, size, step);
                AtlasGlyph byId = cache.glyph(font->glyphFor(c), size, step);
                CHECK(byCharacter.width > 0);
                CHECK(byCharacter.page == byId.page);
                CHECK(byCharacter.x == byId.x);
                CHECK(byCharacter.y == byId.y);
            }
        }
    }
}

TEST_CASE("caches: preloading ASCII fits in one page")
{
    Result<Font> font = Font::loadFile(regularPath);
    REQUIRE(font.has_value());
    CoverageGlyphCache coverage(*font);
    coverage.preloadAscii(16.0f);
    CHECK(coverage.atlas().pageCount() == 1);

    MsdfGlyphCache msdf(*font);
    msdf.preloadAscii();
    CHECK(msdf.atlas().pageCount() == 1);
    AtlasGlyph o = msdf.glyph(font->glyphFor(U'O'));
    CHECK(o.width > 0);
    CHECK(msdf.atlas().bytesPerTexel() == 4);
}

TEST_CASE("caches: clearing starts over at the first page")
{
    Result<Font> font = Font::loadFile(regularPath);
    REQUIRE(font.has_value());
    CoverageGlyphCache cache(*font);
    AtlasGlyph first = cache.characterGlyph(U'a', 20.0f, 0);
    cache.preloadAscii(150.0f);
    CHECK(cache.atlas().pageCount() > 1);
    cache.clear();
    CHECK(cache.atlas().pageCount() == 0);
    AtlasGlyph again = cache.characterGlyph(U'a', 20.0f, 0);
    CHECK(again.page == first.page);
    CHECK(again.x == first.x);
    CHECK(again.width == first.width);
    CHECK(cache.atlas().pageCount() == 1);
}
