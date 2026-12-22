#pragma once

// Our own TrueType font reader (spec §10.4). It reads the tables a renderer
// needs: which glyph draws a character (cmap), how wide each glyph is
// (hmtx), and each glyph's outline (glyf), plus font-wide metrics (head,
// hhea). Glyph outlines are decoded on request, not at load time.
//
// Only TrueType outlines (the `glyf` table) are supported. OpenType fonts
// with CFF outlines, and font collections (.ttc), are refused with
// ErrorCode::Unsupported for now.
//
// Coordinates are in font units: integers on a grid of unitsPerEm per em,
// y pointing up, origin on the baseline at the glyph's left edge.

#include "core/Error.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace osmium::text {

// A glyph's index in the font. 0 is always ".notdef", the glyph fonts draw
// for characters they don't have (often an empty box).
using GlyphId = uint16_t;

struct Point
{
    float x = 0.0f;
    float y = 0.0f;

    bool operator==(const Point&) const = default;
};

enum class SegmentKind
{
    Line,      // straight from `from` to `to`; `control` is unused
    Quadratic, // a quadratic Bézier from `from` to `to`, pulled towards `control`
};

struct Segment
{
    SegmentKind kind = SegmentKind::Line;
    Point from;
    Point control;
    Point to;
};

// A closed loop of segments: each segment starts where the previous one
// ended, and the last one ends where the first one started. Outer contours
// and holes (the inside of an 'O') wind in opposite directions.
struct Contour
{
    std::vector<Segment> segments;
};

struct Bounds
{
    float xMin = 0.0f;
    float yMin = 0.0f;
    float xMax = 0.0f;
    float yMax = 0.0f;
};

struct Outline
{
    std::vector<Contour> contours; // empty for glyphs with no ink, like space
    Bounds bounds;                 // of every point, control points included
};

// Font-wide vertical metrics, in font units.
struct FontMetrics
{
    uint16_t unitsPerEm = 0; // the size of the em square, e.g. 1000 or 2048
    int16_t ascender = 0;    // above the baseline (positive)
    int16_t descender = 0;   // below the baseline (negative)
    int16_t lineGap = 0;     // extra space between lines
};

struct GlyphMetrics
{
    uint16_t advanceWidth = 0;   // how far the pen moves after this glyph
    int16_t leftSideBearing = 0; // from the pen position to the glyph's left edge
};

class Font
{
public:
    // Takes ownership of the font file's bytes and parses its tables.
    static Result<Font> load(std::vector<std::byte> bytes);
    static Result<Font> loadFile(const std::filesystem::path& path);

    const FontMetrics& metrics() const
    {
        return fontMetrics;
    }

    uint32_t glyphCount() const
    {
        return numGlyphs;
    }

    // The glyph for a Unicode code point, or 0 (.notdef) if the font has none.
    GlyphId glyphFor(char32_t codepoint) const;

    GlyphMetrics glyphMetrics(GlyphId glyph) const;

    // Decodes a glyph's outline from the `glyf` table.
    Result<Outline> glyphOutline(GlyphId glyph) const;

private:
    // Where a table lives in `bytes`. Tables are found by offset, never by
    // pointer, so a Font can be moved (which moves `bytes` to a new address)
    // without anything dangling.
    struct TableRange
    {
        size_t offset = 0;
        size_t length = 0;
    };

    enum class CmapFormat
    {
        Format4,  // Unicode BMP (U+0000 to U+FFFF) in ranges
        Format12, // all of Unicode, in groups
    };

    // How a composite glyph places one of its components: a 2x2 matrix
    // (scale, rotation, skew) followed by an offset.
    //   x' = a*x + c*y + dx
    //   y' = b*x + d*y + dy
    struct Transform
    {
        float a = 1.0f;
        float b = 0.0f;
        float c = 0.0f;
        float d = 1.0f;
        float dx = 0.0f;
        float dy = 0.0f;

        Point apply(Point p) const
        {
            return {a * p.x + c * p.y + dx, b * p.x + d * p.y + dy};
        }
        // This transform applied after `inner` (for components of components).
        Transform after(const Transform& inner) const;
    };

    // How much work one glyphOutline() call may still do. A composite glyph
    // can use the same component many times, and components can be composite
    // themselves, so a malicious font could ask for 100 components of 100
    // components of ... and make decoding take practically forever. Every
    // component and every point decoded is counted against this budget,
    // across all levels; running out is an InvalidData error.
    struct DecodeBudget
    {
        uint32_t components = 0;
        uint32_t points = 0;
    };

    Font() = default;

    // Appends a glyph's contours to `outline`, transformed. Composite glyphs
    // call this for each component; `depth` stops fonts whose components
    // refer to each other in a loop, and `budget` stops ones that fan out.
    Result<void> appendGlyph(GlyphId glyph, const Transform& transform, int depth, DecodeBudget& budget,
                             Outline& outline) const;
    Result<void> appendSimpleGlyph(size_t offset, size_t length, int16_t contourCount, const Transform& transform,
                                   DecodeBudget& budget, Outline& outline) const;
    Result<void> appendCompositeGlyph(size_t offset, size_t length, const Transform& transform, int depth,
                                      DecodeBudget& budget, Outline& outline) const;
    // The byte range of a glyph inside `glyf`, from the `loca` table.
    Result<TableRange> glyphRange(GlyphId glyph) const;

    std::vector<std::byte> bytes; // the whole font file
    FontMetrics fontMetrics;
    uint32_t numGlyphs = 0;
    uint16_t numHMetrics = 0;  // hmtx has full metrics for this many glyphs
    bool longLocaOffsets = false;
    TableRange hmtx;
    TableRange loca;
    TableRange glyf;
    TableRange cmapSubtable; // the one Unicode subtable glyphFor() reads
    CmapFormat cmapFormat = CmapFormat::Format4;
};

} // namespace osmium::text
