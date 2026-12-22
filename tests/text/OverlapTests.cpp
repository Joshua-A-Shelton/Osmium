#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "text/CoverageRasterizer.h"
#include "text/Font.h"
#include "text/Overlaps.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

using namespace osmium;
using namespace osmium::text;

namespace {

const char* regularPath = OSMIUM_ASSETS_DIR "/fonts/JetBrainsMono-Regular.ttf";

// A rectangle, wound clockwise (TrueType's direction for outer contours).
Contour rectangle(float x0, float y0, float x1, float y1)
{
    std::vector<Point> points = {{x0, y0}, {x0, y1}, {x1, y1}, {x1, y0}};
    Contour contour;
    for (size_t i = 0; i < points.size(); ++i)
    {
        contour.segments.push_back({SegmentKind::Line, points[i], {}, points[(i + 1) % points.size()]});
    }
    return contour;
}

Contour reversed(const Contour& contour)
{
    Contour result;
    for (auto it = contour.segments.rbegin(); it != contour.segments.rend(); ++it)
    {
        result.segments.push_back({it->kind, it->to, it->control, it->from});
    }
    return result;
}

// The signed area enclosed, summed over contours (overlaps count twice,
// holes subtract), in font units².
double signedArea(const Outline& outline)
{
    auto cross = [](Point a, Point b) { return double(a.x) * b.y - double(a.y) * b.x; };
    double area = 0.0;
    for (const Contour& contour : outline.contours)
    {
        for (const Segment& s : contour.segments)
        {
            area += s.kind == SegmentKind::Line
                        ? cross(s.from, s.to) / 2.0
                        : (cross(s.from, s.control) + cross(s.control, s.to)) / 3.0 + cross(s.from, s.to) / 6.0;
        }
    }
    return std::abs(area);
}

// The area of the ink, measured by the coverage rasterizer (which fills
// overlaps once), in font units².
double inkArea(const Outline& outline, float scale)
{
    Result<GlyphBitmap> bitmap = rasterizeCoverage(outline, scale);
    REQUIRE(bitmap.has_value());
    double pixels = 0.0;
    for (uint8_t value : bitmap->coverage)
    {
        pixels += value / 255.0;
    }
    return pixels / (double(scale) * scale);
}

void checkClosed(const Outline& outline)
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

TEST_CASE("an outline without overlaps comes back unchanged")
{
    Outline square = {{rectangle(0, 0, 100, 100)}, {0, 0, 100, 100}};
    Outline result = removeOverlaps(square);
    REQUIRE(result.contours.size() == 1);
    CHECK(result.contours[0].segments.size() == 4);
    CHECK(signedArea(result) == doctest::Approx(10000.0));

    Result<Font> font = Font::loadFile(regularPath);
    REQUIRE(font.has_value());
    Result<Outline> o = font->glyphOutline(font->glyphFor(U'O'));
    REQUIRE(o.has_value());
    Outline same = removeOverlaps(*o);
    REQUIRE(same.contours.size() == o->contours.size());
    for (size_t c = 0; c < same.contours.size(); ++c)
    {
        REQUIRE(same.contours[c].segments.size() == o->contours[c].segments.size());
    }
}

TEST_CASE("two overlapping squares become one contour around both")
{
    // Overlapping by a 50x50 square: the union is 10000 + 10000 - 2500.
    Outline twoSquares = {{rectangle(0, 0, 100, 100), rectangle(50, 50, 150, 150)}, {0, 0, 150, 150}};
    CHECK(signedArea(twoSquares) == doctest::Approx(20000.0)); // the overlap counted twice
    Outline result = removeOverlaps(twoSquares);
    checkClosed(result);
    REQUIRE(result.contours.size() == 1);
    CHECK(result.contours[0].segments.size() == 8);
    CHECK(signedArea(result) == doctest::Approx(17500.0));
}

TEST_CASE("a plus sign made of two bars becomes one twelve-sided contour")
{
    Outline plus = {{rectangle(0, 40, 100, 60), rectangle(40, 0, 60, 100)}, {0, 0, 100, 100}};
    Outline result = removeOverlaps(plus);
    checkClosed(result);
    REQUIRE(result.contours.size() == 1);
    CHECK(result.contours[0].segments.size() == 12);
    CHECK(signedArea(result) == doctest::Approx(2000.0 + 2000.0 - 400.0));
}

TEST_CASE("a contour buried inside another is dropped; a hole is kept")
{
    Outline buried = {{rectangle(0, 0, 100, 100), rectangle(30, 30, 70, 70)}, {0, 0, 100, 100}};
    Outline result = removeOverlaps(buried);
    REQUIRE(result.contours.size() == 1);
    CHECK(signedArea(result) == doctest::Approx(10000.0));

    Outline frame = {{rectangle(0, 0, 100, 100), reversed(rectangle(30, 30, 70, 70))}, {0, 0, 100, 100}};
    result = removeOverlaps(frame);
    REQUIRE(result.contours.size() == 2);
    CHECK(signedArea(result) == doctest::Approx(10000.0 - 1600.0));
}

TEST_CASE("curves: ⍉ (a backslash over a circle) loses its overlaps")
{
    Result<Font> font = Font::loadFile(regularPath);
    REQUIRE(font.has_value());
    Result<Outline> outline = font->glyphOutline(font->glyphFor(U'⍉'));
    REQUIRE(outline.has_value());
    float scale = 128.0f / font->metrics().unitsPerEm;
    double ink = inkArea(*outline, scale);
    CHECK(signedArea(*outline) > ink * 1.02); // where they cross, counted twice
    Outline result = removeOverlaps(*outline);
    checkClosed(result);
    CHECK(signedArea(result) == doctest::Approx(ink).epsilon(0.005));
}

TEST_CASE("every glyph in the font: closed contours that enclose exactly the ink")
{
    Result<Font> font = Font::loadFile(regularPath);
    REQUIRE(font.has_value());
    float scale = 128.0f / font->metrics().unitsPerEm;
    for (uint32_t id = 0; id < font->glyphCount(); ++id)
    {
        CAPTURE(id);
        Result<Outline> outline = font->glyphOutline(static_cast<GlyphId>(id));
        REQUIRE(outline.has_value());
        if (outline->contours.empty())
        {
            continue;
        }
        Outline result = removeOverlaps(*outline);
        checkClosed(result);
        double ink = inkArea(*outline, scale);
        // Flattening and 8-bit rounding in the rasterizer: 1%, plus a
        // little for tiny glyphs (a period is only ~120 pixels here).
        CHECK(std::abs(signedArea(result) - ink) <= 0.01 * ink + 2.0 / (double(scale) * scale));
    }
}

TEST_CASE("winding: a ray through the corners of a horizontal edge counts once")
{
    // The second square's bottom edge lies on y = 50, so a ray along y = 50
    // passes through both of its corners: the one going up must count, the
    // other (the upper end of nothing, the lower end of the edge going down)
    // must count too, exactly once each, cancelling out.
    Outline twoSquares = {{rectangle(0, 0, 100, 100), rectangle(50, 50, 150, 150)}, {0, 0, 150, 150}};
    CHECK(windingNumber(twoSquares, -1.0, 50.0) == 0);
    CHECK(windingNumber(twoSquares, 25.0, 50.0) != 0);
    CHECK(windingNumber(twoSquares, 175.0, 50.0) == 0);
    CHECK(windingNumber(twoSquares, -1.0, 100.0) == 0); // through the first square's top corners
    CHECK(windingNumber(twoSquares, 125.0, 100.0) != 0);
}

TEST_CASE("a long edge meeting a tiny one at a sharp angle doesn't exhaust the search")
{
    // Glyph 520 in JetBrains Mono has a 360-unit diagonal ending in a
    // 1-unit edge at a sharp angle. Subdividing both edges every step once
    // ran out of budget there, which made removeOverlaps give up on the whole
    // glyph. A bar laid across the glyph makes giving up visible: its
    // overlap would remain, and the area would come out too big.
    Result<Font> font = Font::loadFile(regularPath);
    REQUIRE(font.has_value());
    Result<Outline> outline = font->glyphOutline(520);
    REQUIRE(outline.has_value());
    Outline withBar = *outline;
    withBar.contours.push_back(rectangle(0, 200, 600, 260));
    withBar.bounds.xMin = std::min(withBar.bounds.xMin, 0.0f);
    withBar.bounds.xMax = std::max(withBar.bounds.xMax, 600.0f);
    withBar.bounds.yMin = std::min(withBar.bounds.yMin, 200.0f);
    withBar.bounds.yMax = std::max(withBar.bounds.yMax, 260.0f);
    float scale = 128.0f / font->metrics().unitsPerEm;
    double ink = inkArea(withBar, scale);
    Outline result = removeOverlaps(withBar);
    checkClosed(result);
    CHECK(signedArea(result) == doctest::Approx(ink).epsilon(0.01));
}
