#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "text/CoverageRasterizer.h"
#include "text/Font.h"
#include "text/Msdf.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <string_view>
#include <vector>

using namespace osmium;
using namespace osmium::text;

namespace {

const char* regularPath = OSMIUM_ASSETS_DIR "/fonts/JetBrainsMono-Regular.ttf";

Contour polygon(std::vector<Point> points)
{
    Contour contour;
    for (size_t i = 0; i < points.size(); ++i)
    {
        contour.segments.push_back({SegmentKind::Line, points[i], {}, points[(i + 1) % points.size()]});
    }
    return contour;
}

// Texel (x, y)'s channel c, as stored.
uint8_t channel(const DistanceFieldGlyph& glyph, uint32_t x, uint32_t y, int c)
{
    return glyph.rgba[(y * glyph.width + x) * 4 + c];
}

uint8_t medianOf(uint8_t a, uint8_t b, uint8_t c)
{
    return std::max(std::min(a, b), std::min(std::max(a, b), c));
}

// What a shader sees: the field interpolated (bilinearly, like a GPU
// sampler) at a point in font units. Outside the texel grid reads as 0.
struct Sample
{
    float median = 0.0f;
    float alpha = 0.0f;
};
Sample sampleAt(const DistanceFieldGlyph& glyph, float scale, float fontX, float fontY)
{
    // Texel coordinates, with texel centers at whole numbers.
    float u = fontX * scale - static_cast<float>(glyph.left) - 0.5f;
    float v = static_cast<float>(glyph.top) - fontY * scale - 0.5f;
    float x0 = std::floor(u);
    float y0 = std::floor(v);
    float fx = u - x0;
    float fy = v - y0;
    float result[4] = {};
    for (int dy = 0; dy <= 1; ++dy)
    {
        for (int dx = 0; dx <= 1; ++dx)
        {
            int tx = static_cast<int>(x0) + dx;
            int ty = static_cast<int>(y0) + dy;
            float weight = (dx ? fx : 1.0f - fx) * (dy ? fy : 1.0f - fy);
            if (tx < 0 || ty < 0 || tx >= static_cast<int>(glyph.width) || ty >= static_cast<int>(glyph.height))
            {
                continue;
            }
            for (int c = 0; c < 4; ++c)
            {
                result[c] += weight * channel(glyph, static_cast<uint32_t>(tx), static_cast<uint32_t>(ty), c) / 255.0f;
            }
        }
    }
    return {std::max(std::min(result[0], result[1]), std::min(std::max(result[0], result[1]), result[2])), result[3]};
}

// Rebuilds the glyph from its distance field at 4x the field's resolution
// and compares with the exact outline (the coverage rasterizer at the same
// resolution). Counts pixels the field gets wrong that are clearly away
// from the outline: no pixel within 4 (one field texel) differs from them.
// Pixels right at the outline are expected to differ a little; a wrong
// pixel far from it is an artifact.
struct Artifacts
{
    int median = 0;
    int alpha = 0;
};
Artifacts countArtifacts(const Outline& outline, float scale, const DistanceFieldGlyph& glyph)
{
    float fineScale = scale * 4.0f;
    Result<GlyphBitmap> exact = rasterizeCoverage(outline, fineScale);
    REQUIRE(exact.has_value());
    auto coverage = [&](int x, int y) -> int {
        if (x < 0 || y < 0 || x >= static_cast<int>(exact->width) || y >= static_cast<int>(exact->height))
        {
            return 0;
        }
        return exact->coverage[static_cast<size_t>(y) * exact->width + static_cast<size_t>(x)];
    };
    Artifacts artifacts;
    for (int y = 0; y < static_cast<int>(exact->height); ++y)
    {
        for (int x = 0; x < static_cast<int>(exact->width); ++x)
        {
            int value = coverage(x, y);
            if (value != 0 && value != 255)
            {
                continue;
            }
            bool far = true;
            for (int dy = -4; dy <= 4 && far; ++dy)
            {
                for (int dx = -4; dx <= 4 && far; ++dx)
                {
                    far = coverage(x + dx, y + dy) == value;
                }
            }
            if (!far)
            {
                continue;
            }
            float fontX = (static_cast<float>(exact->left + x) + 0.5f) / fineScale;
            float fontY = (static_cast<float>(exact->top - y) - 0.5f) / fineScale;
            Sample sample = sampleAt(glyph, scale, fontX, fontY);
            bool inside = value == 255;
            artifacts.median += (sample.median > 0.5f) != inside;
            artifacts.alpha += (sample.alpha > 0.5f) != inside;
        }
    }
    return artifacts;
}

} // namespace

TEST_CASE("edge coloring: smooth contours are white, corners share exactly one channel")
{
    // A square: four corners, so four runs, alternating cyan and magenta.
    Outline square = {{polygon({{0, 0}, {0, 100}, {100, 100}, {100, 0}})}, {0, 0, 100, 100}};
    std::vector<ColoredContour> colored = colorEdges(square);
    REQUIRE(colored.size() == 1);
    REQUIRE(colored[0].segments.size() == 4);
    CHECK(colored[0].segments[0].channels == ChannelsCyan);
    CHECK(colored[0].segments[1].channels == ChannelsMagenta);
    CHECK(colored[0].segments[2].channels == ChannelsCyan);
    CHECK(colored[0].segments[3].channels == ChannelsMagenta);

    // A triangle: three runs, so the last one is yellow.
    Outline triangle = {{polygon({{0, 0}, {50, 100}, {100, 0}})}, {0, 0, 100, 100}};
    colored = colorEdges(triangle);
    REQUIRE(colored[0].segments.size() == 3);
    CHECK(colored[0].segments[2].channels == ChannelsYellow);

    Result<Font> font = Font::loadFile(regularPath);
    REQUIRE(font.has_value());
    Result<Outline> o = font->glyphOutline(font->glyphFor(U'O'));
    REQUIRE(o.has_value());
    for (const ColoredContour& contour : colorEdges(*o))
    {
        for (const ColoredSegment& segment : contour.segments)
        {
            CHECK(segment.channels == ChannelsWhite);
        }
    }
}

TEST_CASE("edge coloring holds for every glyph in the font")
{
    Result<Font> font = Font::loadFile(regularPath);
    REQUIRE(font.has_value());
    for (uint32_t id = 0; id < font->glyphCount(); ++id)
    {
        Result<Outline> outline = font->glyphOutline(static_cast<GlyphId>(id));
        REQUIRE(outline.has_value());
        for (const ColoredContour& contour : colorEdges(*outline))
        {
            uint8_t used = 0;
            size_t count = contour.segments.size();
            for (size_t i = 0; i < count; ++i)
            {
                const ColoredSegment& previous = contour.segments[(i + count - 1) % count];
                const ColoredSegment& current = contour.segments[i];
                used |= current.channels;
                CHECK(previous.segment.to == current.segment.from); // still a closed loop
                // Every channel shared by both sides of a join... at a clear
                // corner (direction turns by more than 30°), exactly one.
                auto direction = [](Point a, Point b) {
                    double x = b.x - a.x, y = b.y - a.y, l = std::sqrt(x * x + y * y);
                    return std::pair{x / l, y / l};
                };
                const Segment& ps = previous.segment;
                const Segment& cs = current.segment;
                auto [ax, ay] = direction(ps.kind == SegmentKind::Line || ps.control == ps.to ? ps.from : ps.control, ps.to);
                auto [bx, by] = direction(cs.from, cs.kind == SegmentKind::Line || cs.control == cs.from ? cs.to : cs.control);
                if (ax * bx + ay * by < std::cos(30.0 * 3.14159265 / 180.0))
                {
                    CAPTURE(id);
                    CHECK(std::popcount(static_cast<unsigned>(previous.channels & current.channels)) == 1);
                }
            }
            CHECK(used == ChannelsWhite); // every channel has some edge
        }
    }
}

TEST_CASE("distances are stored exactly, and corners stay sharp")
{
    // A 10x10-texel square with a range of 4 texels: the grid has 3 texels
    // of padding, so the square spans texels 3..12.
    Outline square = {{polygon({{0, 0}, {0, 100}, {100, 100}, {100, 0}})}, {0, 0, 100, 100}};
    Result<DistanceFieldGlyph> field = generateMtsdf(square, 0.1f, 4.0f);
    REQUIRE(field.has_value());
    CHECK(field->width == 16);
    CHECK(field->height == 16);
    CHECK(field->left == -3);
    CHECK(field->top == 13);

    auto median = [&](uint32_t x, uint32_t y) {
        return medianOf(channel(*field, x, y, 0), channel(*field, x, y, 1), channel(*field, x, y, 2));
    };
    // Half a texel inside the left edge: 0.5 + 0.5/4 = 0.625 -> 159.
    CHECK(median(3, 7) == 159);
    CHECK(channel(*field, 3, 7, 3) == 159);
    // Half a texel outside it: 0.5 - 0.5/4 = 0.375 -> 96.
    CHECK(median(2, 7) == 96);
    CHECK(channel(*field, 2, 7, 3) == 96);

    // Diagonally outside the bottom-left corner, 1.5 texels out each way.
    // The true distance is 1.5 * √2 = 2.12 texels (alpha: clamped to 0);
    // MSDF's median gives 1.5, the distance to a *square* corner: that's
    // what lets the shader rebuild the corner sharp instead of round.
    CHECK(channel(*field, 1, 14, 3) == 0);
    CHECK(median(1, 14) == 32); // 0.5 - 1.5/4 = 0.125 -> 32
}

TEST_CASE("real glyphs rebuild without artifacts")
{
    Result<Font> font = Font::loadFile(regularPath);
    REQUIRE(font.has_value());
    float scale = 32.0f / font->metrics().unitsPerEm; // 32 texels per em
    // Λ has a cusp (two curves meeting head-on) under its top, where the
    // nearest edge can't tell inside from outside; ⍉ is a backslash laid
    // over a circle, so its contours overlap. Both once had holes.
    std::u32string_view characters = U"AaBbEeGgKkMmRrSsWwXxZz0123456789@#$%&*{}[]<>/\\|~^éßΛ⍉";
    for (char32_t c : characters)
    {
        CAPTURE(static_cast<uint32_t>(c));
        Result<Outline> outline = font->glyphOutline(font->glyphFor(c));
        REQUIRE(outline.has_value());
        Result<DistanceFieldGlyph> field = generateMtsdf(*outline, scale, 4.0f);
        REQUIRE(field.has_value());
        Artifacts artifacts = countArtifacts(*outline, scale, *field);
        CHECK(artifacts.median == 0);
        CHECK(artifacts.alpha == 0);
    }
}

TEST_CASE("an empty glyph gives an empty field, bad parameters are refused")
{
    Result<DistanceFieldGlyph> empty = generateMtsdf({}, 0.1f, 4.0f);
    REQUIRE(empty.has_value());
    CHECK(empty->width == 0);

    Outline square = {{polygon({{0, 0}, {0, 100}, {100, 100}, {100, 0}})}, {0, 0, 100, 100}};
    CHECK_FALSE(generateMtsdf(square, 0.1f, 0.0f).has_value());
    CHECK_FALSE(generateMtsdf(square, 1000.0f, 4.0f).has_value());
}
