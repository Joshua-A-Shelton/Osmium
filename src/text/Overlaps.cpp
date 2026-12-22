#include "text/Overlaps.h"

#include "text/Geometry.h"
#include "text/Polynomial.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>
#include <vector>

// How it works
// ------------
// 1. Find every point where two edges cross, by subdivision: while two
//    pieces' bounding boxes overlap, cut the bigger in half and keep looking,
//    until the pieces are tiny; their chords then pin the crossing down.
// 2. Split the edges at the crossings, giving both edges at a crossing the
//    very same point, so that the pieces can be linked up again exactly.
// 3. Keep only the pieces on the boundary of the ink: just to one side of a
//    kept piece is ink, just to the other side isn't. Pieces buried inside
//    other contours (ink on both sides) are dropped. Kept pieces are turned
//    so the ink is on their right.
// 4. Link the kept pieces end to start into closed contours.

namespace osmium::text {

using namespace geometry;

namespace {

// Crossings are located to within this, in font units (fonts use whole
// units, so this is far below anything visible).
constexpr double crossingTolerance = 1e-3;
// Parameters this close to 0 or 1 are at an endpoint.
constexpr double endpointTolerance = 1e-7;
// Subdivision steps allowed for one pair of edges. Edges that run along
// each other (overlapping exactly) would otherwise subdivide forever.
constexpr int subdivisionBudget = 4096;
// How far to each side of a piece the inside/outside test looks.
constexpr double sideOffset = 0.05;

struct Box
{
    double xMin, yMin, xMax, yMax;
};

bool overlap(const Box& a, const Box& b)
{
    return a.xMin <= b.xMax && b.xMin <= a.xMax && a.yMin <= b.yMax && b.yMin <= a.yMax;
}

// A piece of an edge, in double precision (font coordinates in floats only
// resolve to about 0.0001 units: too coarse to pin down crossings).
struct Piece
{
    Vec from;
    Vec control; // same as `from` for a line, which keeps the box right
    Vec to;
};

Piece pieceOf(const Segment& edge, double t0, double t1)
{
    Vec from = pointAt(edge, t0);
    Vec control = edge.kind == SegmentKind::Line ? from : from + (0.5 * (t1 - t0)) * tangentAt(edge, t0);
    return {from, control, pointAt(edge, t1)};
}

// The box of a piece's control points contains the piece.
Box boxOf(const Piece& p)
{
    return {std::min({p.from.x, p.control.x, p.to.x}), std::min({p.from.y, p.control.y, p.to.y}),
            std::max({p.from.x, p.control.x, p.to.x}), std::max({p.from.y, p.control.y, p.to.y})};
}

double sizeOf(const Box& b)
{
    return std::max(b.xMax - b.xMin, b.yMax - b.yMin);
}

// A crossing between edges a and b, at parameter ta on a and tb on b.
struct Crossing
{
    double ta;
    double tb;
};

class CrossingFinder
{
public:
    CrossingFinder(const Segment& a, const Segment& b) : edgeA(a), edgeB(b)
    {
    }

    // False if the edges seem to run along each other (the budget ran out).
    bool find(std::vector<Crossing>& crossings)
    {
        search(0.0, 1.0, 0.0, 1.0);
        if (budget < 0)
        {
            return false;
        }
        crossings = found;
        return true;
    }

private:
    void search(double a0, double a1, double b0, double b1)
    {
        if (--budget < 0)
        {
            return;
        }
        Piece pieceA = pieceOf(edgeA, a0, a1);
        Piece pieceB = pieceOf(edgeB, b0, b1);
        Box boxA = boxOf(pieceA);
        Box boxB = boxOf(pieceB);
        if (!overlap(boxA, boxB))
        {
            return;
        }
        if (sizeOf(boxA) < crossingTolerance && sizeOf(boxB) < crossingTolerance)
        {
            record(pieceA, a0, a1, pieceB, b0, b1);
            return;
        }
        // Split only the bigger piece, so the two stay about the same size.
        // Splitting both every time goes badly when one edge is much longer
        // than the other: the long one's piece stays big enough to overlap
        // every piece of the short one, and the pairs to check double each step.
        if (sizeOf(boxA) >= sizeOf(boxB))
        {
            double am = 0.5 * (a0 + a1);
            search(a0, am, b0, b1);
            search(am, a1, b0, b1);
        }
        else
        {
            double bm = 0.5 * (b0 + b1);
            search(a0, a1, b0, bm);
            search(a0, a1, bm, b1);
        }
    }

    // The pieces are tiny now, so each is all but straight: a crossing is
    // where their chords cross. Boxes can overlap without the pieces
    // crossing (curves that only come close, or run side by side), so
    // nothing is recorded unless the chords really do. A crossing near a
    // piece boundary is found by two neighboring pairs of pieces, so
    // near-duplicates are skipped.
    void record(const Piece& pieceA, double a0, double a1, const Piece& pieceB, double b0, double b1)
    {
        Vec da = pieceA.to - pieceA.from;
        Vec db = pieceB.to - pieceB.from;
        double denominator = cross(da, db);
        if (denominator == 0.0)
        {
            return; // parallel
        }
        Vec offset = pieceB.from - pieceA.from;
        double u = cross(offset, db) / denominator;
        double v = cross(offset, da) / denominator;
        constexpr double slack = 1e-9;
        if (u < -slack || u > 1.0 + slack || v < -slack || v > 1.0 + slack)
        {
            return;
        }
        Crossing crossing = {a0 + std::clamp(u, 0.0, 1.0) * (a1 - a0), b0 + std::clamp(v, 0.0, 1.0) * (b1 - b0)};
        Vec here = pointAt(edgeA, crossing.ta);
        for (const Crossing& existing : found)
        {
            if (length(here - pointAt(edgeA, existing.ta)) < 10.0 * crossingTolerance)
            {
                return;
            }
        }
        found.push_back(crossing);
    }

    const Segment& edgeA;
    const Segment& edgeB;
    int budget = subdivisionBudget;
    std::vector<Crossing> found;
};

// Where an edge gets cut: at parameter t, at exactly `point`.
struct Cut
{
    double t;
    Point point;
};

bool atEndpoint(double t)
{
    return t < endpointTolerance || t > 1.0 - endpointTolerance;
}

} // namespace

int windingNumber(const Outline& outline, double x, double y)
{
    // Counts where a ray from (x, y) towards +x crosses the outline: +1 for
    // each crossing going up, -1 going down.
    //
    // A ray through a vertex where two segments meet must count once, not
    // twice or zero times. The rule: a crossing exactly at a segment's end
    // counts only if it's that segment's *lower* end. (Counting by
    // parameter instead, "t in [0, 1)", goes wrong next to horizontal edges:
    // it takes the upper end of segments going down.)
    int winding = 0;
    auto count = [&](double crossX, double dy) {
        if (crossX > x)
        {
            winding += dy > 0.0 ? 1 : -1;
        }
    };
    for (const Contour& contour : outline.contours)
    {
        for (const Segment& s : contour.segments)
        {
            Vec p0 = toVec(s.from);
            Vec p2 = toVec(s.to);
            // The ends: compared exactly, so a vertex is never missed or
            // counted by both of its segments.
            double startDy = s.kind == SegmentKind::Line ? p2.y - p0.y : 2.0 * (s.control.y - p0.y);
            double endDy = s.kind == SegmentKind::Line ? p2.y - p0.y : 2.0 * (p2.y - s.control.y);
            if (p0.y == y && startDy > 0.0)
            {
                count(p0.x, startDy); // the start is the lower end of an upward crossing
            }
            if (p2.y == y && endDy < 0.0)
            {
                count(p2.x, endDy); // the end is the lower end of a downward crossing
            }

            // Crossings strictly between the ends.
            if (s.kind == SegmentKind::Line)
            {
                double dy = p2.y - p0.y;
                if (dy != 0.0)
                {
                    double t = (y - p0.y) / dy;
                    if (t > 0.0 && t < 1.0 && p0.y != y && p2.y != y)
                    {
                        count(p0.x + t * (p2.x - p0.x), dy);
                    }
                }
                continue;
            }
            // y(t) = (1-t)² y0 + 2t(1-t) y1 + t² y2 = y, as a*t² + b*t + c = 0.
            Vec p1 = toVec(s.control);
            double a = p0.y - 2.0 * p1.y + p2.y;
            double b = 2.0 * (p1.y - p0.y);
            double c = p0.y - y;
            double roots[2];
            int rootCount = solveQuadratic(roots, a, b, c);
            for (int i = 0; i < rootCount; ++i)
            {
                double t = roots[i];
                // A root at an end was handled exactly above.
                bool atStart = p0.y == y && std::abs(t) < 1e-9;
                bool atEnd = p2.y == y && std::abs(1.0 - t) < 1e-9;
                double dy = 2.0 * a * t + b; // y'(t): which way the curve crosses
                if (t > 0.0 && t < 1.0 && !atStart && !atEnd && dy != 0.0)
                {
                    count(pointAt(s, t).x, dy);
                }
            }
        }
    }
    return winding;
}

Outline removeOverlaps(const Outline& outline)
{
    // Every edge, flattened into one list; degenerate (zero-length) edges
    // have no direction and no area, so they're left out.
    std::vector<Segment> edges;
    for (const Contour& contour : outline.contours)
    {
        for (const Segment& segment : contour.segments)
        {
            if (!isDegenerate(segment))
            {
                edges.push_back(segment);
            }
        }
    }

    // --- 1 and 2: find the crossings, and where each edge gets cut ---
    std::vector<std::vector<Cut>> cuts(edges.size());
    for (size_t i = 0; i < edges.size(); ++i)
    {
        Box boxI = boxOf(pieceOf(edges[i], 0.0, 1.0));
        for (size_t j = i + 1; j < edges.size(); ++j)
        {
            if (!overlap(boxI, boxOf(pieceOf(edges[j], 0.0, 1.0))))
            {
                continue; // the quick, common case
            }
            std::vector<Crossing> crossings;
            if (!CrossingFinder(edges[i], edges[j]).find(crossings))
            {
                return outline; // edges running along each other: not handled
            }
            for (const Crossing& crossing : crossings)
            {
                bool endI = atEndpoint(crossing.ta);
                bool endJ = atEndpoint(crossing.tb);
                if (endI && endJ)
                {
                    continue; // where two edges meet end to end: not a crossing
                }
                // Both edges are cut at one and the same point. If the
                // crossing is at one edge's endpoint (a T-junction), that
                // endpoint is the point, so the pieces still meet exactly.
                Point point = endI   ? (crossing.ta < 0.5 ? edges[i].from : edges[i].to)
                              : endJ ? (crossing.tb < 0.5 ? edges[j].from : edges[j].to)
                                     : toPoint(pointAt(edges[i], crossing.ta));
                if (!endI)
                {
                    cuts[i].push_back({crossing.ta, point});
                }
                if (!endJ)
                {
                    cuts[j].push_back({crossing.tb, point});
                }
            }
        }
    }

    // Cut every edge into pieces.
    std::vector<Segment> pieces;
    for (size_t i = 0; i < edges.size(); ++i)
    {
        std::vector<Cut>& edgeCuts = cuts[i];
        std::sort(edgeCuts.begin(), edgeCuts.end(), [](const Cut& a, const Cut& b) { return a.t < b.t; });
        double t0 = 0.0;
        Point from = edges[i].from;
        for (const Cut& cut : edgeCuts)
        {
            if (cut.t - t0 < endpointTolerance)
            {
                continue; // two crossings at the same spot
            }
            Segment piece = subSegment(edges[i], t0, cut.t);
            piece.from = from;
            piece.to = cut.point;
            pieces.push_back(piece);
            t0 = cut.t;
            from = cut.point;
        }
        Segment last = subSegment(edges[i], t0, 1.0);
        last.from = from;
        last.to = edges[i].to;
        pieces.push_back(last);
    }

    // --- 3: keep the pieces on the boundary of the ink ---
    std::vector<Segment> boundary;
    for (Segment& piece : pieces)
    {
        if (isDegenerate(piece))
        {
            continue;
        }
        Vec middle = pointAt(piece, 0.5);
        Vec left = normalized(tangentAt(piece, 0.5));
        left = {-left.y, left.x}; // turned a quarter to the left
        bool inkLeft = windingNumber(outline, middle.x + sideOffset * left.x, middle.y + sideOffset * left.y) != 0;
        bool inkRight = windingNumber(outline, middle.x - sideOffset * left.x, middle.y - sideOffset * left.y) != 0;
        if (inkLeft == inkRight)
        {
            continue; // buried in ink, or (cancelled out) outside it
        }
        if (inkLeft)
        {
            // Turn it round, so the ink is on its right like every other edge.
            std::swap(piece.from, piece.to);
        }
        boundary.push_back(piece);
    }

    // --- 4: link the pieces into closed contours ---
    // Pieces by start point. Points are compared exactly: pieces meet at
    // the original vertices or at the shared crossing points.
    auto key = [](Point p) { return std::pair{p.x, p.y}; };
    std::multimap<std::pair<float, float>, size_t> byStart;
    for (size_t i = 0; i < boundary.size(); ++i)
    {
        byStart.emplace(key(boundary[i].from), i);
    }
    std::vector<bool> used(boundary.size(), false);
    Outline result;
    result.bounds = outline.bounds; // the ink can only have shrunk
    for (size_t first = 0; first < boundary.size(); ++first)
    {
        if (used[first])
        {
            continue;
        }
        Contour contour;
        size_t current = first;
        while (true)
        {
            used[current] = true;
            contour.segments.push_back(boundary[current]);
            Point end = boundary[current].to;
            if (end == boundary[first].from)
            {
                break; // closed
            }
            size_t next = boundary.size();
            auto [begin, finish] = byStart.equal_range(key(end));
            for (auto it = begin; it != finish; ++it)
            {
                if (!used[it->second])
                {
                    next = it->second;
                    break;
                }
            }
            if (next == boundary.size())
            {
                return outline; // can't close the loop: give up safely
            }
            current = next;
        }
        result.contours.push_back(std::move(contour));
    }
    return result;
}

} // namespace osmium::text
