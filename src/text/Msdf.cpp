#include "text/Msdf.h"

#include "text/CoverageRasterizer.h" // maxGlyphBitmapSide
#include "text/Geometry.h"
#include "text/Overlaps.h"
#include "text/Polynomial.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <limits>
#include <numbers>

namespace osmium::text {

namespace {

using namespace geometry;

// Splits a segment at parameter t.
void split(const Segment& s, double t, Segment& first, Segment& second)
{
    first = subSegment(s, 0.0, t);
    second = subSegment(s, t, 1.0);
    first.from = s.from; // exact, not recomputed
    second.to = s.to;
    second.from = first.to;
}

// --- Edge coloring -------------------------------------------------------

// Two segments meet at a corner when the direction turns by more than
// about 8 degrees (sin 8° ≈ 0.14), or reverses. Smooth joins in TrueType
// outlines are exactly straight, so any small threshold works for them.
constexpr double cornerSine = 0.14;

bool isCorner(Vec arriving, Vec leaving)
{
    Vec a = normalized(arriving);
    Vec b = normalized(leaving);
    return dot(a, b) <= 0.0 || std::abs(cross(a, b)) > cornerSine;
}

} // namespace

std::vector<ColoredContour> colorEdges(const Outline& outline)
{
    std::vector<ColoredContour> result;
    for (const Contour& contour : outline.contours)
    {
        std::vector<Segment> segments;
        for (const Segment& segment : contour.segments)
        {
            if (!isDegenerate(segment))
            {
                segments.push_back(segment);
            }
        }
        if (segments.empty())
        {
            continue;
        }

        // Corner i is where segment i-1 ends and segment i begins.
        auto findCorners = [&] {
            std::vector<size_t> corners;
            for (size_t i = 0; i < segments.size(); ++i)
            {
                const Segment& previous = segments[(i + segments.size() - 1) % segments.size()];
                if (isCorner(endDirection(previous), startDirection(segments[i])))
                {
                    corners.push_back(i);
                }
            }
            return corners;
        };
        std::vector<size_t> corners = findCorners();

        ColoredContour colored;
        if (corners.empty())
        {
            // Smooth all the way round (an 'O'): no corner to keep sharp,
            // so every channel holds the same, ordinary distance.
            for (const Segment& segment : segments)
            {
                colored.segments.push_back({segment, ChannelsWhite});
            }
        }
        else if (corners.size() == 1)
        {
            // A teardrop: one corner. Start at the corner and color the
            // first third cyan, the middle white and the last third magenta,
            // so the two edges at the corner (cyan, magenta) share only blue.
            // That needs at least three segments, so split if there are fewer.
            std::rotate(segments.begin(), segments.begin() + static_cast<std::ptrdiff_t>(corners[0]), segments.end());
            if (segments.size() == 1)
            {
                Segment a, rest, b, c;
                split(segments[0], 1.0 / 3.0, a, rest);
                split(rest, 0.5, b, c);
                segments = {a, b, c};
            }
            else if (segments.size() == 2)
            {
                Segment a, b, c, d;
                split(segments[0], 0.5, a, b);
                split(segments[1], 0.5, c, d);
                segments = {a, b, c, d};
            }
            constexpr uint8_t thirds[3] = {ChannelsCyan, ChannelsWhite, ChannelsMagenta};
            for (size_t i = 0; i < segments.size(); ++i)
            {
                colored.segments.push_back({segments[i], thirds[i * 3 / segments.size()]});
            }
        }
        else
        {
            // Several corners: the runs of segments between corners take
            // turns being cyan and magenta. Any two of cyan, magenta and
            // yellow share exactly one channel. With an odd number of runs
            // the last run would meet the first in the same color, so it
            // becomes yellow instead.
            std::rotate(segments.begin(), segments.begin() + static_cast<std::ptrdiff_t>(corners[0]), segments.end());
            corners = findCorners();
            size_t runCount = corners.size();
            size_t run = 0;
            size_t nextCorner = 1;
            for (size_t i = 0; i < segments.size(); ++i)
            {
                if (nextCorner < corners.size() && i == corners[nextCorner])
                {
                    ++run;
                    ++nextCorner;
                }
                uint8_t channels = (run % 2 == 0) ? ChannelsCyan : ChannelsMagenta;
                if (runCount % 2 == 1 && run == runCount - 1)
                {
                    channels = ChannelsYellow;
                }
                colored.segments.push_back({segments[i], channels});
            }
        }
        result.push_back(std::move(colored));
    }
    return result;
}

namespace {

// --- Distance from a point to one segment ---------------------------------

// The signed distance from a point to one segment, plus what's needed to
// compare it with other segments' and to turn it into a pseudo-distance.
// Sign: positive when the point is to the left of the segment's direction
// (generateMtsdf flips it if the font's outlines wind the other way).
struct EdgeDistance
{
    double distance = std::numeric_limits<double>::infinity(); // signed, true distance
    // When the nearest point is an endpoint: how far the point is from
    // straight out sideways (|cos| of the angle between the segment's
    // direction there and the way to the point). Breaks ties at corners,
    // where two segments are equally close: the one the point is more
    // squarely beside wins. 0 when the nearest point is inside the segment.
    double orthogonality = 0.0;
    // The distance to the segment's tangent line, extended past its ends.
    // Equal to `distance` unless the point lies beyond an endpoint.
    double pseudoDistance = std::numeric_limits<double>::infinity();
};

// Is `a` closer than `b`?
bool closer(const EdgeDistance& a, const EdgeDistance& b)
{
    double da = std::abs(a.distance);
    double db = std::abs(b.distance);
    return da < db || (da == db && a.orthogonality < b.orthogonality);
}

double nonZeroSign(double value)
{
    return value > 0.0 ? 1.0 : -1.0;
}

// Fills in an EdgeDistance whose nearest point is an endpoint: `q` is the
// endpoint, `direction` the segment's direction there, and `beyond` says
// whether the point lies past that end (behind the start, or after the end),
// where the pseudo-distance uses the extended tangent line.
EdgeDistance endpointDistance(Vec p, Vec q, Vec direction, bool beyond)
{
    Vec offset = p - q;
    Vec unit = normalized(direction);
    double d = length(offset);
    EdgeDistance result;
    result.distance = nonZeroSign(cross(direction, offset)) * d;
    result.orthogonality = d == 0.0 ? 0.0 : std::abs(dot(unit, normalized(offset)));
    result.pseudoDistance = beyond ? cross(unit, offset) : result.distance;
    return result;
}

EdgeDistance lineDistance(Vec p, Vec p0, Vec p1)
{
    Vec d = p1 - p0;
    double t = dot(p - p0, d) / dot(d, d); // where p projects onto the line
    if (t <= 0.0)
    {
        return endpointDistance(p, p0, d, t < 0.0);
    }
    if (t >= 1.0)
    {
        return endpointDistance(p, p1, d, t > 1.0);
    }
    Vec offset = p - lerp(p0, p1, t);
    EdgeDistance result;
    result.distance = nonZeroSign(cross(d, offset)) * length(offset);
    result.pseudoDistance = result.distance;
    return result;
}

// The curve is B(t) = p0 + 2t(p1 - p0) + t²(p2 - 2p1 + p0). The nearest
// point to p is where (B(t) - p) is perpendicular to the tangent B'(t):
//   (B(t) - p) · B'(t) = 0,
// which expands to a cubic in t. Its roots inside (0, 1) and the two
// endpoints are the candidates; the closest one wins.
EdgeDistance quadraticDistance(Vec p, Vec p0, Vec p1, Vec p2)
{
    Vec qa = p0 - p;
    Vec ab = p1 - p0;
    Vec br = p2 - p1 - ab; // p2 - 2p1 + p0
    double a = dot(br, br);
    double b = 3.0 * dot(ab, br);
    double c = 2.0 * dot(ab, ab) + dot(qa, br);
    double d = dot(qa, ab);
    double roots[3];
    int rootCount = solveCubic(roots, a, b, c, d);

    Segment segment = {SegmentKind::Quadratic, toPoint(p0), toPoint(p1), toPoint(p2)};
    Vec startDir = startDirection(segment);
    Vec endDir = endDirection(segment);

    // Start with the endpoints, then see whether a point inside is closer.
    EdgeDistance best = endpointDistance(p, p0, startDir, dot(p - p0, startDir) < 0.0);
    EdgeDistance atEnd = endpointDistance(p, p2, endDir, dot(p - p2, endDir) > 0.0);
    if (closer(atEnd, best))
    {
        best = atEnd;
    }
    for (int i = 0; i < rootCount; ++i)
    {
        double t = roots[i];
        if (t <= 0.0 || t >= 1.0)
        {
            continue;
        }
        Vec onCurve = p0 + (2.0 * t) * ab + (t * t) * br;
        Vec tangent = 2.0 * (ab + t * br);
        Vec offset = p - onCurve;
        EdgeDistance inside;
        inside.distance = nonZeroSign(cross(tangent, offset)) * length(offset);
        inside.pseudoDistance = inside.distance;
        if (closer(inside, best))
        {
            best = inside;
        }
    }
    return best;
}

EdgeDistance segmentDistance(Vec p, const Segment& s)
{
    if (s.kind == SegmentKind::Line)
    {
        return lineDistance(p, toVec(s.from), toVec(s.to));
    }
    return quadraticDistance(p, toVec(s.from), toVec(s.control), toVec(s.to));
}

// --- Error correction ------------------------------------------------------

float median(float a, float b, float c)
{
    return std::max(std::min(a, b), std::min(std::max(a, b), c));
}

// Do texels `a` and `b` (neighbors, RGB in 0..1) clash, with `a` the one to
// fix? A distance can change by at most the distance between two texels,
// `threshold` in stored units. A field the GPU interpolates between a and b
// goes wrong when two channels both jump by more than that, across 0.5,
// while the texels agree on inside/outside: in between, the median can
// cross 0.5 where there is no edge (a speck or a notch). Of the pair, the
// texel whose third channel is farther from 0.5 (farther from any edge,
// where flattening it to a plain distance costs nothing visible) is fixed.
bool clashes(const float* a, const float* b, float threshold)
{
    bool aInside = median(a[0], a[1], a[2]) > 0.5f;
    bool bInside = median(b[0], b[1], b[2]) > 0.5f;
    if (aInside != bInside)
    {
        return false; // a real edge lies between them
    }
    auto allOneSide = [](const float* t) {
        return (t[0] > 0.5f && t[1] > 0.5f && t[2] > 0.5f) || (t[0] < 0.5f && t[1] < 0.5f && t[2] < 0.5f);
    };
    if (allOneSide(a) || allOneSide(b))
    {
        return false;
    }
    int flipped[3];
    int flippedCount = 0;
    int unchanged = -1;
    for (int c = 0; c < 3; ++c)
    {
        if ((a[c] > 0.5f) != (b[c] > 0.5f))
        {
            flipped[flippedCount++] = c;
        }
        else
        {
            unchanged = c;
        }
    }
    if (flippedCount != 2)
    {
        return false;
    }
    return std::abs(a[flipped[0]] - b[flipped[0]]) >= threshold &&
           std::abs(a[flipped[1]] - b[flipped[1]]) >= threshold &&
           std::abs(a[unchanged] - 0.5f) >= std::abs(b[unchanged] - 0.5f);
}

// Flattens every clashing texel's RGB to their median: it then acts as an
// ordinary distance there, which can't produce a false edge.
void correctClashes(std::vector<float>& texels, uint32_t width, uint32_t height, float range)
{
    // Slightly above one texel's worth, so exact one-texel changes (which
    // are legitimate) don't count.
    float threshold = 1.001f / range;
    std::vector<uint8_t> clashing(static_cast<size_t>(width) * height, 0);
    for (uint32_t y = 0; y < height; ++y)
    {
        for (uint32_t x = 0; x < width; ++x)
        {
            const float* self = &texels[(static_cast<size_t>(y) * width + x) * 4];
            for (int dy = -1; dy <= 1; ++dy)
            {
                for (int dx = -1; dx <= 1; ++dx)
                {
                    int nx = static_cast<int>(x) + dx;
                    int ny = static_cast<int>(y) + dy;
                    if ((dx == 0 && dy == 0) || nx < 0 || ny < 0 || nx >= static_cast<int>(width) ||
                        ny >= static_cast<int>(height))
                    {
                        continue;
                    }
                    const float* other = &texels[(static_cast<size_t>(ny) * width + static_cast<size_t>(nx)) * 4];
                    // Diagonal neighbors are √2 texels apart.
                    float limit = (dx != 0 && dy != 0) ? threshold * std::numbers::sqrt2_v<float> : threshold;
                    if (clashes(self, other, limit))
                    {
                        clashing[static_cast<size_t>(y) * width + x] = 1;
                    }
                }
            }
        }
    }
    for (size_t i = 0; i < clashing.size(); ++i)
    {
        if (clashing[i])
        {
            float* t = &texels[i * 4];
            float m = median(t[0], t[1], t[2]);
            t[0] = t[1] = t[2] = m;
        }
    }
}

// A second check, which only MTSDF can do: rebuild the field between
// texels the way the GPU will (bilinear interpolation inside each 2x2 cell)
// and compare the median's inside/outside with the true distance in alpha.
// Where they disagree at a point that alpha says is clearly away from the
// outline (more than half a texel), the channels are misbehaving there, as
// at very sharp inside corners (the notch under the top of a 'Λ'). The
// cell's texels get the true distance in RGB as well: sharp corners need
// differing channels only right at the outline, never away from it.
// Returns how many texels were changed.
size_t correctInterpolation(std::vector<float>& texels, uint32_t width, uint32_t height, float range)
{
    float margin = 0.5f / range;
    std::vector<uint8_t> flatten(static_cast<size_t>(width) * height, 0);
    constexpr float steps[3] = {0.25f, 0.5f, 0.75f};
    for (uint32_t y = 0; y + 1 < height; ++y)
    {
        for (uint32_t x = 0; x + 1 < width; ++x)
        {
            size_t corners[4] = {static_cast<size_t>(y) * width + x, static_cast<size_t>(y) * width + x + 1,
                                 static_cast<size_t>(y + 1) * width + x, static_cast<size_t>(y + 1) * width + x + 1};
            bool bad = false;
            for (float fy : steps)
            {
                for (float fx : steps)
                {
                    float weights[4] = {(1 - fx) * (1 - fy), fx * (1 - fy), (1 - fx) * fy, fx * fy};
                    float value[4] = {};
                    for (int k = 0; k < 4; ++k)
                    {
                        for (int c = 0; c < 4; ++c)
                        {
                            value[c] += weights[k] * texels[corners[k] * 4 + c];
                        }
                    }
                    float trueDistance = value[3];
                    if (std::abs(trueDistance - 0.5f) > margin &&
                        (median(value[0], value[1], value[2]) > 0.5f) != (trueDistance > 0.5f))
                    {
                        bad = true;
                    }
                }
            }
            if (bad)
            {
                for (size_t corner : corners)
                {
                    flatten[corner] = 1;
                }
            }
        }
    }
    size_t changed = 0;
    for (size_t i = 0; i < flatten.size(); ++i)
    {
        if (flatten[i])
        {
            float* t = &texels[i * 4];
            t[0] = t[1] = t[2] = t[3];
            ++changed;
        }
    }
    return changed;
}

// Twice the signed area the outline encloses (shoelace, plus each curve's
// extra area). Its sign tells which way the outer contours wind.
double windingArea(const Outline& outline)
{
    double area = 0.0;
    for (const Contour& contour : outline.contours)
    {
        for (const Segment& s : contour.segments)
        {
            Vec p0 = toVec(s.from);
            Vec p2 = toVec(s.to);
            area += cross(p0, p2);
            if (s.kind == SegmentKind::Quadratic)
            {
                Vec p1 = toVec(s.control);
                // A curve encloses 2/3 of the triangle its points make.
                area += (2.0 / 3.0) * cross(p1 - p0, p2 - p0);
            }
        }
    }
    return area;
}

} // namespace

Result<DistanceFieldGlyph> generateMtsdf(const Outline& original, float scale, float range)
{
    DistanceFieldGlyph glyph;
    // Distances must be to the ink's real boundary: where contours overlap,
    // edges inside other contours would otherwise count (spec §10.4).
    Outline outline = removeOverlaps(original);
    std::vector<ColoredContour> contours = colorEdges(outline);
    if (contours.empty())
    {
        return glyph;
    }
    if (!(scale > 0.0f && range > 0.0f))
    {
        return fail(ErrorCode::InvalidData, "distance field scale and range must be positive");
    }

    // The texel grid covers the ink plus half the range on every side (where
    // the field fades to 0), and one more texel so that interpolating at the
    // very edge of the range still reads texels of this glyph.
    float padding = std::ceil(range * 0.5f) + 1.0f;
    float left = std::floor(outline.bounds.xMin * scale) - padding;
    float right = std::ceil(outline.bounds.xMax * scale) + padding;
    float bottom = std::floor(outline.bounds.yMin * scale) - padding;
    float top = std::ceil(outline.bounds.yMax * scale) + padding;
    float width = right - left;
    float height = top - bottom;
    if (!(width > 0.0f && height > 0.0f && width <= maxGlyphBitmapSide && height <= maxGlyphBitmapSide))
    {
        return fail(ErrorCode::InvalidData, std::format("distance field would be {}x{} texels", width, height));
    }
    glyph.width = static_cast<uint32_t>(width);
    glyph.height = static_cast<uint32_t>(height);
    glyph.left = static_cast<int32_t>(left);
    glyph.top = static_cast<int32_t>(top);

    // Distances are computed with "inside is to the left". TrueType's outer
    // contours run clockwise (inside on the right), which makes the winding
    // area negative; flip the signs so that inside is positive either way.
    double orientation = windingArea(outline) < 0.0 ? -1.0 : 1.0;

    std::vector<float> texels(static_cast<size_t>(glyph.width) * glyph.height * 4);
    for (uint32_t y = 0; y < glyph.height; ++y)
    {
        for (uint32_t x = 0; x < glyph.width; ++x)
        {
            // The texel's center, in font units.
            Vec p = {(left + static_cast<double>(x) + 0.5) / scale, (top - static_cast<double>(y) - 0.5) / scale};

            // The closest edge per channel, and the closest edge overall.
            std::array<EdgeDistance, 3> channelBest;
            EdgeDistance overallBest;
            for (const ColoredContour& contour : contours)
            {
                for (const ColoredSegment& edge : contour.segments)
                {
                    EdgeDistance distance = segmentDistance(p, edge.segment);
                    for (int c = 0; c < 3; ++c)
                    {
                        if ((edge.channels & (1u << c)) && closer(distance, channelBest[c]))
                        {
                            channelBest[c] = distance;
                        }
                    }
                    if (closer(distance, overallBest))
                    {
                        overallBest = distance;
                    }
                }
            }

            // Font units to texels, then to 0..1 with the edge at 0.5. Each
            // channel stores its closest edge's pseudo-distance: the
            // distance to that edge's line, extended past its ends, which is
            // what keeps the field straight-edged up to the corner.
            float* texel = &texels[(static_cast<size_t>(y) * glyph.width + x) * 4];
            auto encode = [&](double distance) {
                return static_cast<float>(orientation * distance * scale / range + 0.5);
            };
            for (int c = 0; c < 3; ++c)
            {
                texel[c] = encode(channelBest[c].pseudoDistance);
            }
            // Alpha, the true distance, takes its sign from the winding
            // number rather than from the nearest edge. The nearest edge can
            // be ambiguous: at a cusp (two curves meeting head-on, like the
            // notch under the top of a 'Λ'), a point can be equally close
            // and equally to the side of both, which disagree. Where
            // contours overlap, the nearest edge may be inside the ink.
            double magnitude = std::abs(overallBest.distance);
            bool inside = windingNumber(outline, p.x, p.y) != 0;
            texel[3] = static_cast<float>((inside ? magnitude : -magnitude) * scale / range + 0.5);
        }
    }

    // Clamp to what 8 bits will store before looking for clashes: the GPU
    // interpolates the stored values, so that's what has to be consistent.
    for (float& value : texels)
    {
        value = std::clamp(value, 0.0f, 1.0f);
    }
    correctClashes(texels, glyph.width, glyph.height, range);
    correctInterpolation(texels, glyph.width, glyph.height, range);

    glyph.rgba.resize(texels.size());
    for (size_t i = 0; i < texels.size(); ++i)
    {
        glyph.rgba[i] = static_cast<uint8_t>(std::lround(texels[i] * 255.0f));
    }
    return glyph;
}

} // namespace osmium::text
