#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "text/CoverageRasterizer.h"
#include "text/Font.h"

#include <cmath>
#include <cstdint>
#include <vector>

using namespace osmium;
using namespace osmium::text;

namespace {

const char* regularPath = OSMIUM_ASSETS_DIR "/fonts/JetBrainsMono-Regular.ttf";

// A closed polygon of straight lines through `points`, in font units.
Contour polygon(std::vector<Point> points)
{
    Contour contour;
    for (size_t i = 0; i < points.size(); ++i)
    {
        contour.segments.push_back({SegmentKind::Line, points[i], {}, points[(i + 1) % points.size()]});
    }
    return contour;
}

Outline outlineOf(std::vector<Contour> contours, Bounds bounds)
{
    return {std::move(contours), bounds};
}

// Total coverage, in pixels (a fully covered pixel counts 1).
double totalCoverage(const GlyphBitmap& bitmap)
{
    double sum = 0.0;
    for (uint8_t value : bitmap.coverage)
    {
        sum += value / 255.0;
    }
    return sum;
}

uint8_t at(const GlyphBitmap& bitmap, uint32_t x, uint32_t y)
{
    return bitmap.coverage[y * bitmap.width + x];
}

// The exact area an outline encloses, in font units² (Green's theorem: the
// shoelace formula, plus the exact extra area of each quadratic curve).
double outlineArea(const Outline& outline)
{
    auto cross = [](Point a, Point b) { return double(a.x) * b.y - double(a.y) * b.x; };
    double area = 0.0;
    for (const Contour& contour : outline.contours)
    {
        for (const Segment& s : contour.segments)
        {
            if (s.kind == SegmentKind::Line)
            {
                area += cross(s.from, s.to) / 2.0;
            }
            else
            {
                area += (cross(s.from, s.control) + cross(s.control, s.to)) / 3.0 + cross(s.from, s.to) / 6.0;
            }
        }
    }
    return std::abs(area);
}

} // namespace

TEST_CASE("a pixel-aligned square is fully covered, with nothing outside")
{
    // 100 units at 0.1 pixels per unit: exactly 10x10 pixels.
    Outline square = outlineOf({polygon({{0, 0}, {0, 100}, {100, 100}, {100, 0}})}, {0, 0, 100, 100});
    Result<GlyphBitmap> bitmap = rasterizeCoverage(square, 0.1f);
    REQUIRE(bitmap.has_value());
    CHECK(bitmap->width == 10);
    CHECK(bitmap->height == 10);
    CHECK(bitmap->left == 0);
    CHECK(bitmap->top == 10);
    for (uint8_t value : bitmap->coverage)
    {
        CHECK(value == 255);
    }
}

TEST_CASE("a half-pixel shift half-covers the edge columns")
{
    Outline square = outlineOf({polygon({{0, 0}, {0, 100}, {100, 100}, {100, 0}})}, {0, 0, 100, 100});
    Result<GlyphBitmap> bitmap = rasterizeCoverage(square, 0.1f, 0.5f);
    REQUIRE(bitmap.has_value());
    REQUIRE(bitmap->width == 11);
    for (uint32_t y = 0; y < bitmap->height; ++y)
    {
        CHECK(at(*bitmap, 0, y) == 128); // 0.5 * 255 = 127.5, rounded
        CHECK(at(*bitmap, 5, y) == 255);
        CHECK(at(*bitmap, 10, y) == 128);
    }
}

TEST_CASE("winding direction doesn't matter, and holes are empty")
{
    // Outer square one way, inner square the other way: a frame.
    Outline frame = outlineOf({polygon({{0, 0}, {0, 100}, {100, 100}, {100, 0}}),
                               polygon({{30, 30}, {70, 30}, {70, 70}, {30, 70}})},
                              {0, 0, 100, 100});
    Result<GlyphBitmap> bitmap = rasterizeCoverage(frame, 0.1f);
    REQUIRE(bitmap.has_value());
    CHECK(at(*bitmap, 1, 1) == 255);
    CHECK(at(*bitmap, 5, 5) == 0); // inside the hole
    CHECK(totalCoverage(*bitmap) == doctest::Approx(100.0 - 16.0));
}

TEST_CASE("a diagonal edge is covered by exact area")
{
    // A right triangle with legs of 10 pixels: area 50, and each pixel the
    // diagonal crosses is exactly half covered.
    Outline triangle = outlineOf({polygon({{0, 0}, {100, 0}, {0, 100}})}, {0, 0, 100, 100});
    Result<GlyphBitmap> bitmap = rasterizeCoverage(triangle, 0.1f);
    REQUIRE(bitmap.has_value());
    CHECK(totalCoverage(*bitmap) == doctest::Approx(50.0).epsilon(0.002));
    for (uint32_t i = 0; i < 10; ++i)
    {
        // y points down in the bitmap, so the diagonal runs from the top-left
        // pixel to the bottom-right one.
        CHECK(at(*bitmap, i, i) == 128);
    }
}

TEST_CASE("real glyphs: coverage adds up to the outline's exact area")
{
    Result<Font> font = Font::loadFile(regularPath);
    REQUIRE(font.has_value());
    for (char32_t c : {U'O', U'e', U'a', U'g', U'S', U'0', U'&'})
    {
        CAPTURE(static_cast<uint32_t>(c));
        Result<Outline> outline = font->glyphOutline(font->glyphFor(c));
        REQUIRE(outline.has_value());
        float scale = 16.0f / font->metrics().unitsPerEm;
        double expected = outlineArea(*outline) * scale * scale;
        for (float offset : {0.0f, 0.25f, 0.5f, 0.75f})
        {
            Result<GlyphBitmap> bitmap = rasterizeCoverage(*outline, scale, offset);
            REQUIRE(bitmap.has_value());
            // Flattening and 8-bit rounding both lose a little.
            CHECK(totalCoverage(*bitmap) == doctest::Approx(expected).epsilon(0.01));
        }
    }
}

TEST_CASE("an absurd size is refused")
{
    Outline square = outlineOf({polygon({{0, 0}, {0, 100}, {100, 100}, {100, 0}})}, {0, 0, 100, 100});
    Result<GlyphBitmap> bitmap = rasterizeCoverage(square, 1000.0f);
    REQUIRE_FALSE(bitmap.has_value());
    CHECK(bitmap.error().code == ErrorCode::InvalidData);
}

TEST_CASE("a glyph with no ink gives an empty bitmap")
{
    Result<GlyphBitmap> bitmap = rasterizeCoverage({}, 0.1f);
    REQUIRE(bitmap.has_value());
    CHECK(bitmap->width == 0);
    CHECK(bitmap->coverage.empty());
}
