#include "text/CoverageRasterizer.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

// How it works
// ------------
// Think of one row of pixels as a strip, and of the glyph's edges as lines
// crossing it. Walking along the row from the left, every time we cross an
// edge we either enter the glyph or leave it. So if each edge records, in
// the cells it passes through, "from here on to the right, coverage changes
// by this much", a running sum along the row gives every pixel's coverage.
//
// An edge piece inside one row and one column covers `h` of the row's
// height (signed: +h for edges going down, -h going up, so that entering
// and leaving cancel). Within its own cell only the part of the cell to the
// right of the edge is covered, which for a straight piece is
// 1 - (the piece's average x within the cell). The rest of `h` takes effect
// from the next cell on. So the piece adds h * (1 - f) to its cell and
// h * f to the next one, where f is that average x. That is exact, not an
// approximation, because coverage within a cell is linear in x.
//
// Curves are cut into short straight lines first ("flattening"), close
// enough to the curve that the difference can't be seen.

namespace osmium::text {

namespace {

// How far a flattened curve may stray from the real one, in pixels.
constexpr float flatteningTolerance = 1.0f / 16.0f;
constexpr int maxLinesPerCurve = 64;

// Signed area contributions for one bitmap, one row of cells at a time.
class Accumulator
{
public:
    Accumulator(uint32_t bitmapWidth, uint32_t bitmapHeight)
        : width(bitmapWidth), height(bitmapHeight), stride(bitmapWidth + 2),
          cells(static_cast<size_t>(stride) * bitmapHeight, 0.0f)
    {
        // Two spare cells per row: an edge on the bitmap's right border
        // writes to cell `width`, and its next cell is `width + 1`.
    }

    // A straight edge from a to b, in pixels (y down, origin at the bitmap's top-left).
    void addLine(Point a, Point b)
    {
        if (a.y == b.y)
        {
            return; // horizontal: crosses no row, changes no coverage
        }
        float direction = 1.0f;
        if (a.y > b.y)
        {
            std::swap(a, b);
            direction = -1.0f;
        }
        float dxdy = (b.x - a.x) / (b.y - a.y);
        int firstRow = std::max(0, static_cast<int>(std::floor(a.y)));
        int endRow = std::min(static_cast<int>(height), static_cast<int>(std::ceil(b.y)));
        for (int row = firstRow; row < endRow; ++row)
        {
            // The part of the edge inside this row.
            float yTop = std::max(static_cast<float>(row), a.y);
            float yBottom = std::min(static_cast<float>(row + 1), b.y);
            if (yBottom <= yTop)
            {
                continue;
            }
            float xTop = a.x + (yTop - a.y) * dxdy;
            float xBottom = a.x + (yBottom - a.y) * dxdy;
            addRowPiece(static_cast<uint32_t>(row), xTop, xBottom, (yBottom - yTop) * direction);
        }
    }

    // Running sums along each row: signed area becomes coverage.
    std::vector<uint8_t> resolve() const
    {
        std::vector<uint8_t> coverage(static_cast<size_t>(width) * height);
        for (uint32_t row = 0; row < height; ++row)
        {
            const float* rowCells = &cells[static_cast<size_t>(row) * stride];
            float sum = 0.0f;
            for (uint32_t x = 0; x < width; ++x)
            {
                sum += rowCells[x];
                // abs: outer contours may wind either way. min: where two
                // contours overlap, coverage adds up past 1 (nonzero filling).
                float value = std::min(std::abs(sum), 1.0f);
                coverage[static_cast<size_t>(row) * width + x] = static_cast<uint8_t>(std::lround(value * 255.0f));
            }
        }
        return coverage;
    }

private:
    // The part of an edge inside one row, from xa (at its top) to xb (at its
    // bottom), covering `h` of the row's height. Split at every pixel
    // boundary it crosses, so each piece lies in one cell.
    void addRowPiece(uint32_t row, float xa, float xb, float h)
    {
        float* rowCells = &cells[static_cast<size_t>(row) * stride];
        float maxX = static_cast<float>(width);
        float x0 = std::clamp(std::min(xa, xb), 0.0f, maxX);
        float x1 = std::clamp(std::max(xa, xb), 0.0f, maxX);
        if (x1 - x0 < 1e-6f)
        {
            addCellPiece(rowCells, x0, x0, h); // (near) vertical
            return;
        }
        // The edge is straight, so its height is shared between the cells
        // in proportion to the width it spans in each.
        float start = x0;
        while (start < x1)
        {
            float end = std::min(x1, std::floor(start) + 1.0f);
            addCellPiece(rowCells, start, end, h * (end - start) / (x1 - x0));
            start = end;
        }
    }

    // A piece of edge inside one cell, spanning x from start to end.
    static void addCellPiece(float* rowCells, float start, float end, float h)
    {
        float cell = std::floor(start);
        float f = (start + end) * 0.5f - cell; // average x within the cell, 0..1
        size_t index = static_cast<size_t>(cell);
        rowCells[index] += h * (1.0f - f);
        rowCells[index + 1] += h * f;
    }

    uint32_t width;
    uint32_t height;
    uint32_t stride;
    std::vector<float> cells;
};

// Cuts a quadratic Bézier into lines. The most a line can stray from the
// curve it replaces is |p0 - 2*p1 + p2| / (4 * n²) for n equal steps, so n
// is picked to keep that under the tolerance.
void addQuadratic(Accumulator& accumulator, Point p0, Point p1, Point p2)
{
    float dx = p0.x - 2.0f * p1.x + p2.x;
    float dy = p0.y - 2.0f * p1.y + p2.y;
    float deviation = std::sqrt(dx * dx + dy * dy);
    int lines = static_cast<int>(std::ceil(std::sqrt(deviation / (4.0f * flatteningTolerance))));
    lines = std::clamp(lines, 1, maxLinesPerCurve);

    Point previous = p0;
    for (int i = 1; i <= lines; ++i)
    {
        float t = static_cast<float>(i) / static_cast<float>(lines);
        float u = 1.0f - t;
        Point next = {u * u * p0.x + 2.0f * u * t * p1.x + t * t * p2.x,
                      u * u * p0.y + 2.0f * u * t * p1.y + t * t * p2.y};
        accumulator.addLine(previous, next);
        previous = next;
    }
}

} // namespace

Result<GlyphBitmap> rasterizeCoverage(const Outline& outline, float scale, float offsetX)
{
    GlyphBitmap bitmap;
    if (outline.contours.empty())
    {
        return bitmap;
    }

    // The bitmap is the outline's bounds, scaled and rounded outwards to
    // whole pixels.
    float left = std::floor(outline.bounds.xMin * scale + offsetX);
    float right = std::ceil(outline.bounds.xMax * scale + offsetX);
    float bottom = std::floor(outline.bounds.yMin * scale);
    float top = std::ceil(outline.bounds.yMax * scale);
    float width = right - left;
    float height = top - bottom;
    if (!(width >= 0.0f && height >= 0.0f && width <= maxGlyphBitmapSide && height <= maxGlyphBitmapSide))
    {
        return fail(ErrorCode::InvalidData, std::format("glyph bitmap would be {}x{} pixels", width, height));
    }
    bitmap.width = static_cast<uint32_t>(width);
    bitmap.height = static_cast<uint32_t>(height);
    bitmap.left = static_cast<int32_t>(left);
    bitmap.top = static_cast<int32_t>(top);

    // Font units (y up, origin at the pen) to bitmap pixels (y down,
    // origin at the bitmap's top-left).
    auto toPixels = [&](Point p) { return Point{p.x * scale + offsetX - left, top - p.y * scale}; };

    Accumulator accumulator(bitmap.width, bitmap.height);
    for (const Contour& contour : outline.contours)
    {
        for (const Segment& segment : contour.segments)
        {
            if (segment.kind == SegmentKind::Line)
            {
                accumulator.addLine(toPixels(segment.from), toPixels(segment.to));
            }
            else
            {
                addQuadratic(accumulator, toPixels(segment.from), toPixels(segment.control), toPixels(segment.to));
            }
        }
    }
    bitmap.coverage = accumulator.resolve();
    return bitmap;
}

} // namespace osmium::text
