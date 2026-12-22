#include "text/Font.h"

#include "core/File.h"
#include "text/BigEndianReader.h"

#include <algorithm>
#include <format>
#include <optional>
#include <span>
#include <utility>

// The TrueType/OpenType format is documented in Microsoft's OpenType
// specification (learn.microsoft.com/typography/opentype/spec) and Apple's
// TrueType Reference Manual. Section names below refer to the former.

namespace osmium::text {

namespace {

// Table tags are four ASCII characters, stored as one big-endian uint32.
constexpr uint32_t tag(const char (&name)[5])
{
    return (static_cast<uint32_t>(name[0]) << 24) | (static_cast<uint32_t>(name[1]) << 16) |
           (static_cast<uint32_t>(name[2]) << 8) | static_cast<uint32_t>(name[3]);
}

// How deep composite glyphs may nest. Real fonts use one or two levels; the
// limit only exists to stop a font whose components form a loop.
constexpr int maxCompositeDepth = 8;

// The most components and points one glyph outline may use, counted across
// every level of nesting. Real glyphs stay far below these: a few
// components, and a few hundred points even for complex CJK glyphs. The
// limits only exist to stop fonts built to make decoding take forever.
constexpr uint32_t maxComponentsPerOutline = 1024;
constexpr uint32_t maxPointsPerOutline = 65536;

std::unexpected<Error> invalid(std::string message)
{
    return fail(ErrorCode::InvalidData, "font: " + std::move(message));
}

Point midpoint(Point a, Point b)
{
    return {(a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f};
}

// --- Turning TrueType points into segments ----------------------------------
//
// A TrueType contour is a list of points, each either ON the curve or OFF it
// (a quadratic Bézier control point). Two ON points in a row make a line;
// ON-OFF-ON makes a curve. Two OFF points in a row imply an ON point exactly
// halfway between them, which the font leaves out to save space.

struct ContourPoint
{
    Point position;
    bool onCurve = false;
};

void appendContour(std::span<const ContourPoint> points, Outline& outline)
{
    if (points.size() < 2)
    {
        return; // a lone point draws nothing
    }

    // Find a starting point that is on the curve: the first point if it is,
    // else the last if that is, else the implied midpoint between them.
    size_t count = points.size();
    size_t begin = 0; // first point to visit after the start
    size_t end = count;
    Point start;
    if (points[0].onCurve)
    {
        start = points[0].position;
        begin = 1;
    }
    else if (points[count - 1].onCurve)
    {
        start = points[count - 1].position;
        end = count - 1;
    }
    else
    {
        start = midpoint(points[count - 1].position, points[0].position);
    }

    Contour contour;
    Point current = start;
    std::optional<Point> control; // an OFF point waiting for its curve's end

    // Each ON point ends a segment: a curve if a control point is waiting,
    // otherwise a line.
    auto addOnPoint = [&](Point p) {
        if (control)
        {
            contour.segments.push_back({SegmentKind::Quadratic, current, *control, p});
            control.reset();
        }
        else if (p != current) // skip zero-length lines
        {
            contour.segments.push_back({SegmentKind::Line, current, {}, p});
        }
        current = p;
    };
    // An OFF point after another OFF point first ends the earlier curve at
    // the implied midpoint between them.
    auto addOffPoint = [&](Point p) {
        if (control)
        {
            Point implied = midpoint(*control, p);
            contour.segments.push_back({SegmentKind::Quadratic, current, *control, implied});
            current = implied;
        }
        control = p;
    };

    for (size_t i = begin; i < end; ++i)
    {
        if (points[i].onCurve)
        {
            addOnPoint(points[i].position);
        }
        else
        {
            addOffPoint(points[i].position);
        }
    }
    addOnPoint(start); // close the contour

    if (!contour.segments.empty())
    {
        outline.contours.push_back(std::move(contour));
    }
}

void computeBounds(Outline& outline)
{
    bool first = true;
    auto include = [&](Point p) {
        if (first)
        {
            outline.bounds = {p.x, p.y, p.x, p.y};
            first = false;
            return;
        }
        outline.bounds.xMin = std::min(outline.bounds.xMin, p.x);
        outline.bounds.yMin = std::min(outline.bounds.yMin, p.y);
        outline.bounds.xMax = std::max(outline.bounds.xMax, p.x);
        outline.bounds.yMax = std::max(outline.bounds.yMax, p.y);
    };
    for (const Contour& contour : outline.contours)
    {
        for (const Segment& segment : contour.segments)
        {
            include(segment.from);
            if (segment.kind == SegmentKind::Quadratic)
            {
                include(segment.control);
            }
        }
    }
}

} // namespace

// --- Loading ------------------------------------------------------------------

Result<Font> Font::loadFile(const std::filesystem::path& path)
{
    Result<std::vector<std::byte>> bytes = readFile(path);
    if (!bytes)
    {
        return std::unexpected(bytes.error());
    }
    return load(std::move(*bytes));
}

Result<Font> Font::load(std::vector<std::byte> fileBytes)
{
    Font font;
    font.bytes = std::move(fileBytes);
    std::span<const std::byte> data = font.bytes;

    // --- Table directory ("Organization of an OpenType Font") ---
    BigEndianReader directory(data);
    uint32_t version = directory.u32();
    uint16_t tableCount = directory.u16();
    directory.skip(6); // searchRange, entrySelector, rangeShift: only for binary search
    if (!directory.ok())
    {
        return invalid("file too short for a table directory");
    }
    if (version == tag("OTTO"))
    {
        return fail(ErrorCode::Unsupported, "font: CFF outlines aren't supported yet, only TrueType (glyf)");
    }
    if (version == tag("ttcf"))
    {
        return fail(ErrorCode::Unsupported, "font: font collections (.ttc) aren't supported yet");
    }
    if (version != 0x00010000 && version != tag("true"))
    {
        return invalid("not a TrueType font");
    }

    std::optional<TableRange> head, hhea, maxp, hmtx, loca, glyf, cmap;
    for (uint16_t i = 0; i < tableCount; ++i)
    {
        uint32_t tableTag = directory.u32();
        directory.skip(4); // checksum
        uint32_t offset = directory.u32();
        uint32_t length = directory.u32();
        if (!directory.ok())
        {
            return invalid("table directory is truncated");
        }
        // Every table must lie inside the file: checked once here, so the
        // parsers below can trust a table's range.
        if (offset > data.size() || length > data.size() - offset)
        {
            return invalid("a table lies outside the file");
        }
        TableRange range = {offset, length};
        switch (tableTag)
        {
        case tag("head"):
            head = range;
            break;
        case tag("hhea"):
            hhea = range;
            break;
        case tag("maxp"):
            maxp = range;
            break;
        case tag("hmtx"):
            hmtx = range;
            break;
        case tag("loca"):
            loca = range;
            break;
        case tag("glyf"):
            glyf = range;
            break;
        case tag("cmap"):
            cmap = range;
            break;
        default:
            break; // tables Osmium doesn't read (yet): GSUB, GPOS, name, ...
        }
    }
    if (!head || !hhea || !maxp || !hmtx || !loca || !glyf || !cmap)
    {
        return invalid("a required table is missing (head, hhea, maxp, hmtx, loca, glyf or cmap)");
    }

    // --- head: units per em and the loca format ---
    BigEndianReader headReader(data.subspan(head->offset, head->length));
    headReader.seek(18);
    font.fontMetrics.unitsPerEm = headReader.u16();
    headReader.seek(50);
    int16_t indexToLocFormat = headReader.i16();
    if (!headReader.ok() || font.fontMetrics.unitsPerEm == 0)
    {
        return invalid("bad head table");
    }
    font.longLocaOffsets = indexToLocFormat == 1;

    // --- hhea: vertical metrics and how many glyphs have full hmtx entries ---
    BigEndianReader hheaReader(data.subspan(hhea->offset, hhea->length));
    hheaReader.seek(4);
    font.fontMetrics.ascender = hheaReader.i16();
    font.fontMetrics.descender = hheaReader.i16();
    font.fontMetrics.lineGap = hheaReader.i16();
    hheaReader.seek(34);
    font.numHMetrics = hheaReader.u16();
    if (!hheaReader.ok())
    {
        return invalid("bad hhea table");
    }

    // --- maxp: the glyph count ---
    BigEndianReader maxpReader(data.subspan(maxp->offset, maxp->length));
    maxpReader.seek(4);
    font.numGlyphs = maxpReader.u16();
    if (!maxpReader.ok() || font.numGlyphs == 0)
    {
        return invalid("bad maxp table");
    }

    // --- hmtx and loca: check their sizes now, so lookups needn't ---
    // hmtx: numHMetrics (advance, bearing) pairs, then one bearing for each
    // remaining glyph (they all share the last advance width).
    if (font.numHMetrics == 0 || font.numHMetrics > font.numGlyphs ||
        hmtx->length < size_t{font.numHMetrics} * 4 + size_t{font.numGlyphs - font.numHMetrics} * 2)
    {
        return invalid("hmtx table is too short");
    }
    // loca: one offset per glyph plus one, so glyph i spans [loca[i], loca[i+1]).
    size_t locaEntrySize = font.longLocaOffsets ? 4 : 2;
    if (loca->length < (size_t{font.numGlyphs} + 1) * locaEntrySize)
    {
        return invalid("loca table is too short");
    }
    font.hmtx = *hmtx;
    font.loca = *loca;
    font.glyf = *glyf;

    // --- cmap: pick the best Unicode subtable ---
    // A cmap holds several subtables for different platforms and encodings.
    // We want Unicode: format 12 covers all of it, format 4 only the Basic
    // Multilingual Plane (U+0000 to U+FFFF), so 12 wins when both exist.
    BigEndianReader cmapReader(data.subspan(cmap->offset, cmap->length));
    cmapReader.skip(2); // version
    uint16_t subtableCount = cmapReader.u16();
    std::optional<TableRange> format4, format12;
    for (uint16_t i = 0; i < subtableCount; ++i)
    {
        uint16_t platform = cmapReader.u16();
        uint16_t encoding = cmapReader.u16();
        uint32_t offset = cmapReader.u32();
        if (!cmapReader.ok())
        {
            return invalid("cmap table is truncated");
        }
        // Unicode subtables: platform 0 (Unicode, any encoding), or platform
        // 3 (Windows) with encoding 1 (BMP) or 10 (full repertoire).
        bool unicode = platform == 0 || (platform == 3 && (encoding == 1 || encoding == 10));
        if (!unicode || offset >= cmap->length)
        {
            continue;
        }
        TableRange subtable = {cmap->offset + offset, cmap->length - offset};
        BigEndianReader formatReader(data.subspan(subtable.offset, subtable.length));
        uint16_t format = formatReader.u16();
        if (formatReader.ok() && format == 4)
        {
            format4 = subtable;
        }
        else if (formatReader.ok() && format == 12)
        {
            format12 = subtable;
        }
    }
    if (format12)
    {
        font.cmapSubtable = *format12;
        font.cmapFormat = CmapFormat::Format12;
    }
    else if (format4)
    {
        font.cmapSubtable = *format4;
        font.cmapFormat = CmapFormat::Format4;
    }
    else
    {
        return fail(ErrorCode::Unsupported, "font: no Unicode cmap subtable in format 4 or 12");
    }

    return font;
}

// --- Character to glyph (cmap) --------------------------------------------------

GlyphId Font::glyphFor(char32_t codepoint) const
{
    BigEndianReader reader(std::span<const std::byte>(bytes).subspan(cmapSubtable.offset, cmapSubtable.length));
    uint32_t glyph = 0;

    if (cmapFormat == CmapFormat::Format12)
    {
        // Groups of consecutive characters mapped to consecutive glyphs,
        // sorted by start character: binary search for the right one.
        reader.seek(12);
        uint32_t groupCount = reader.u32();
        uint32_t low = 0;
        uint32_t high = groupCount;
        while (low < high && reader.ok())
        {
            uint32_t middle = low + (high - low) / 2;
            reader.seek(16 + size_t{middle} * 12);
            uint32_t startChar = reader.u32();
            uint32_t endChar = reader.u32();
            uint32_t startGlyph = reader.u32();
            if (codepoint < startChar)
            {
                high = middle;
            }
            else if (codepoint > endChar)
            {
                low = middle + 1;
            }
            else
            {
                glyph = startGlyph + (codepoint - startChar);
                break;
            }
        }
    }
    else
    {
        // Format 4: segments of characters, stored as four parallel arrays
        // (endCode, startCode, idDelta, idRangeOffset) of segCount entries.
        if (codepoint > 0xFFFF)
        {
            return 0; // format 4 only covers the BMP
        }
        reader.seek(6);
        uint16_t segCount = reader.u16() / 2;
        size_t endCodes = 14;
        size_t startCodes = endCodes + size_t{segCount} * 2 + 2; // +2: reservedPad
        size_t idDeltas = startCodes + size_t{segCount} * 2;
        size_t idRangeOffsets = idDeltas + size_t{segCount} * 2;

        // The first segment whose endCode >= codepoint (endCodes are sorted).
        uint16_t low = 0;
        uint16_t high = segCount;
        while (low < high && reader.ok())
        {
            uint16_t middle = static_cast<uint16_t>(low + (high - low) / 2);
            reader.seek(endCodes + size_t{middle} * 2);
            if (reader.u16() < codepoint)
            {
                low = static_cast<uint16_t>(middle + 1);
            }
            else
            {
                high = middle;
            }
        }
        if (low < segCount)
        {
            uint16_t segment = low;
            reader.seek(startCodes + size_t{segment} * 2);
            uint16_t startCode = reader.u16();
            reader.seek(idDeltas + size_t{segment} * 2);
            uint16_t idDelta = reader.u16();
            size_t rangeOffsetPosition = idRangeOffsets + size_t{segment} * 2;
            reader.seek(rangeOffsetPosition);
            uint16_t idRangeOffset = reader.u16();
            if (codepoint >= startCode)
            {
                if (idRangeOffset == 0)
                {
                    // Arithmetic is modulo 65536, as the spec requires.
                    glyph = static_cast<uint16_t>(codepoint + idDelta);
                }
                else
                {
                    // idRangeOffset is relative to its own position in the
                    // table: a famously odd trick from the format's design.
                    reader.seek(rangeOffsetPosition + idRangeOffset + (codepoint - startCode) * 2);
                    uint16_t mapped = reader.u16();
                    glyph = mapped == 0 ? 0 : static_cast<uint16_t>(mapped + idDelta);
                }
            }
        }
    }

    if (!reader.ok() || glyph >= numGlyphs)
    {
        return 0; // a broken cmap maps to .notdef rather than to a bad glyph
    }
    return static_cast<GlyphId>(glyph);
}

// --- Glyph metrics (hmtx) ---------------------------------------------------------

GlyphMetrics Font::glyphMetrics(GlyphId glyph) const
{
    if (glyph >= numGlyphs)
    {
        return {};
    }
    // Load() checked hmtx's size, so these reads stay inside it.
    BigEndianReader reader(std::span<const std::byte>(bytes).subspan(hmtx.offset, hmtx.length));
    GlyphMetrics metrics;
    if (glyph < numHMetrics)
    {
        reader.seek(size_t{glyph} * 4);
        metrics.advanceWidth = reader.u16();
        metrics.leftSideBearing = reader.i16();
    }
    else
    {
        // Glyphs past numHMetrics share the last advance width (monospaced
        // fonts often store just one) and have only a bearing of their own.
        reader.seek((size_t{numHMetrics} - 1) * 4);
        metrics.advanceWidth = reader.u16();
        reader.seek(size_t{numHMetrics} * 4 + (size_t{glyph} - numHMetrics) * 2);
        metrics.leftSideBearing = reader.i16();
    }
    return metrics;
}

// --- Glyph outlines (loca + glyf) --------------------------------------------------

Font::Transform Font::Transform::after(const Transform& inner) const
{
    // Applying `inner` and then this one, as a single transform.
    Transform combined;
    combined.a = a * inner.a + c * inner.b;
    combined.b = b * inner.a + d * inner.b;
    combined.c = a * inner.c + c * inner.d;
    combined.d = b * inner.c + d * inner.d;
    Point offset = apply({inner.dx, inner.dy});
    combined.dx = offset.x;
    combined.dy = offset.y;
    return combined;
}

Result<Font::TableRange> Font::glyphRange(GlyphId glyph) const
{
    BigEndianReader reader(std::span<const std::byte>(bytes).subspan(loca.offset, loca.length));
    size_t start = 0;
    size_t end = 0;
    if (longLocaOffsets)
    {
        reader.seek(size_t{glyph} * 4);
        start = reader.u32();
        end = reader.u32();
    }
    else
    {
        // Short offsets are stored halved, to fit 128 KB of glyf in 16 bits.
        reader.seek(size_t{glyph} * 2);
        start = size_t{reader.u16()} * 2;
        end = size_t{reader.u16()} * 2;
    }
    if (!reader.ok() || start > end || end > glyf.length)
    {
        return invalid(std::format("bad loca entry for glyph {}", glyph));
    }
    return TableRange{glyf.offset + start, end - start};
}

Result<Outline> Font::glyphOutline(GlyphId glyph) const
{
    if (glyph >= numGlyphs)
    {
        return invalid(std::format("glyph {} out of range (the font has {})", glyph, numGlyphs));
    }
    Outline outline;
    DecodeBudget budget;
    if (Result<void> appended = appendGlyph(glyph, Transform{}, 0, budget, outline); !appended)
    {
        return std::unexpected(appended.error());
    }
    computeBounds(outline);
    return outline;
}

Result<void> Font::appendGlyph(GlyphId glyph, const Transform& transform, int depth, DecodeBudget& budget,
                               Outline& outline) const
{
    Result<TableRange> range = glyphRange(glyph);
    if (!range)
    {
        return std::unexpected(range.error());
    }
    if (range->length == 0)
    {
        return {}; // no outline at all: space and other blank glyphs
    }

    // Glyph header: contour count, then a bounding box we recompute anyway.
    BigEndianReader reader(std::span<const std::byte>(bytes).subspan(range->offset, range->length));
    int16_t contourCount = reader.i16();
    if (!reader.ok())
    {
        return invalid(std::format("glyph {} is truncated", glyph));
    }
    // A negative contour count marks a composite glyph, built from others.
    if (contourCount < 0)
    {
        return appendCompositeGlyph(range->offset, range->length, transform, depth, budget, outline);
    }
    return appendSimpleGlyph(range->offset, range->length, contourCount, transform, budget, outline);
}

Result<void> Font::appendSimpleGlyph(size_t offset, size_t length, int16_t contourCount, const Transform& transform,
                                     DecodeBudget& budget, Outline& outline) const
{
    // Layout ("Simple Glyph Description"): header (10 bytes), the last point
    // index of each contour, hinting instructions (skipped: we don't hint),
    // then flags, x coordinates and y coordinates for every point.
    BigEndianReader reader(std::span<const std::byte>(bytes).subspan(offset, length));
    reader.seek(10);

    std::vector<uint16_t> contourEnds(static_cast<size_t>(contourCount));
    for (uint16_t& end : contourEnds)
    {
        end = reader.u16();
    }
    if (!reader.ok())
    {
        return invalid("glyph contour table is truncated");
    }
    size_t pointCount = contourEnds.empty() ? 0 : size_t{contourEnds.back()} + 1;
    for (size_t i = 1; i < contourEnds.size(); ++i)
    {
        if (contourEnds[i] < contourEnds[i - 1])
        {
            return invalid("glyph contour ends are out of order");
        }
    }
    // Each point needs at least one flag byte, so a point count larger than
    // the glyph's size is corrupt; refusing it here also stops a broken
    // font from making us allocate a huge vector.
    if (pointCount > length)
    {
        return invalid("glyph has more points than bytes");
    }
    budget.points += static_cast<uint32_t>(pointCount);
    if (budget.points > maxPointsPerOutline)
    {
        return invalid("glyph outline has too many points");
    }

    uint16_t instructionLength = reader.u16();
    reader.skip(instructionLength);

    // Flags, run-length encoded: a REPEAT flag says how many more points
    // share the same flags.
    constexpr uint8_t onCurve = 0x01;
    constexpr uint8_t xShort = 0x02;   // x is 1 byte, sign in xSameOrPositive
    constexpr uint8_t yShort = 0x04;   // y likewise
    constexpr uint8_t repeat = 0x08;   // the next byte is a repeat count
    constexpr uint8_t xSameOrPositive = 0x10; // short: positive; long: x unchanged (no bytes)
    constexpr uint8_t ySameOrPositive = 0x20;

    std::vector<uint8_t> flags;
    flags.reserve(pointCount);
    while (flags.size() < pointCount && reader.ok())
    {
        uint8_t flag = reader.u8();
        flags.push_back(flag);
        if (flag & repeat)
        {
            uint8_t count = reader.u8();
            for (uint8_t i = 0; i < count && flags.size() < pointCount; ++i)
            {
                flags.push_back(flag);
            }
        }
    }

    // Coordinates are deltas from the previous point, all x first, then all y.
    std::vector<ContourPoint> points(pointCount);
    int32_t x = 0;
    for (size_t i = 0; i < pointCount && reader.ok(); ++i)
    {
        if (flags[i] & xShort)
        {
            int32_t delta = reader.u8();
            x += (flags[i] & xSameOrPositive) ? delta : -delta;
        }
        else if (!(flags[i] & xSameOrPositive))
        {
            x += reader.i16();
        }
        points[i].position.x = static_cast<float>(x);
        points[i].onCurve = (flags[i] & onCurve) != 0;
    }
    int32_t y = 0;
    for (size_t i = 0; i < pointCount && reader.ok(); ++i)
    {
        if (flags[i] & yShort)
        {
            int32_t delta = reader.u8();
            y += (flags[i] & ySameOrPositive) ? delta : -delta;
        }
        else if (!(flags[i] & ySameOrPositive))
        {
            y += reader.i16();
        }
        points[i].position.y = static_cast<float>(y);
    }
    if (!reader.ok())
    {
        return invalid("glyph point data is truncated");
    }

    for (ContourPoint& point : points)
    {
        point.position = transform.apply(point.position);
    }

    // Split the points into contours and turn each into segments.
    size_t first = 0;
    for (uint16_t end : contourEnds)
    {
        size_t last = end; // inclusive
        appendContour(std::span<const ContourPoint>(points).subspan(first, last + 1 - first), outline);
        first = last + 1;
    }
    return {};
}

Result<void> Font::appendCompositeGlyph(size_t offset, size_t length, const Transform& transform, int depth,
                                        DecodeBudget& budget, Outline& outline) const
{
    if (depth >= maxCompositeDepth)
    {
        return invalid("composite glyphs nest too deeply (a loop?)");
    }

    // Layout ("Composite Glyph Description"): after the 10-byte header, a
    // list of components, each a glyph index plus how to place it.
    constexpr uint16_t argsAreWords = 0x0001;    // offsets are 16-bit, not 8-bit
    constexpr uint16_t argsAreXYValues = 0x0002; // offsets are x/y, not point numbers
    constexpr uint16_t haveScale = 0x0008;       // one scale for x and y
    constexpr uint16_t moreComponents = 0x0020;
    constexpr uint16_t haveXYScale = 0x0040;          // separate x and y scales
    constexpr uint16_t haveTwoByTwo = 0x0080;         // a full 2x2 matrix
    constexpr uint16_t scaledComponentOffset = 0x0800; // scale the offset too (Apple's convention)

    BigEndianReader reader(std::span<const std::byte>(bytes).subspan(offset, length));
    reader.seek(10);
    uint16_t flags = 0;
    do
    {
        flags = reader.u16();
        GlyphId component = reader.u16();
        if (++budget.components > maxComponentsPerOutline)
        {
            return invalid("composite glyph uses too many components");
        }

        int32_t argument1 = 0;
        int32_t argument2 = 0;
        if (flags & argsAreWords)
        {
            argument1 = reader.i16();
            argument2 = reader.i16();
        }
        else
        {
            argument1 = reader.i8();
            argument2 = reader.i8();
        }
        if (!(flags & argsAreXYValues))
        {
            // Placing a component by matching up point numbers is rare in
            // practice; support it when a font we care about needs it.
            return fail(ErrorCode::Unsupported, "font: composite glyphs placed by point matching aren't supported");
        }

        Transform local;
        if (flags & haveScale)
        {
            local.a = local.d = reader.f2dot14();
        }
        else if (flags & haveXYScale)
        {
            local.a = reader.f2dot14();
            local.d = reader.f2dot14();
        }
        else if (flags & haveTwoByTwo)
        {
            local.a = reader.f2dot14();
            local.b = reader.f2dot14();
            local.c = reader.f2dot14();
            local.d = reader.f2dot14();
        }
        if (!reader.ok())
        {
            return invalid("composite glyph is truncated");
        }

        // By default (Microsoft's convention) the offset isn't scaled.
        Point placement = {static_cast<float>(argument1), static_cast<float>(argument2)};
        if (flags & scaledComponentOffset)
        {
            placement = {local.a * placement.x + local.c * placement.y, local.b * placement.x + local.d * placement.y};
        }
        local.dx = placement.x;
        local.dy = placement.y;

        if (Result<void> appended = appendGlyph(component, transform.after(local), depth + 1, budget, outline);
            !appended)
        {
            return appended;
        }
    } while (flags & moreComponents);
    // Composite glyphs may end with hinting instructions, which we skip.
    return {};
}

} // namespace osmium::text
