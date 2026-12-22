#pragma once

// Small 2D geometry helpers shared by the MSDF generator and overlap
// removal: vectors in double precision, and points, tangents and pieces of
// outline segments. Header-only: every function is tiny.

#include "text/Font.h"

#include <cmath>

namespace osmium::text::geometry {

struct Vec
{
    double x = 0.0;
    double y = 0.0;
};

inline Vec operator+(Vec a, Vec b)
{
    return {a.x + b.x, a.y + b.y};
}
inline Vec operator-(Vec a, Vec b)
{
    return {a.x - b.x, a.y - b.y};
}
inline Vec operator*(double s, Vec v)
{
    return {s * v.x, s * v.y};
}
inline double dot(Vec a, Vec b)
{
    return a.x * b.x + a.y * b.y;
}
// The z of the 3D cross product: positive when b points to the left of a.
inline double cross(Vec a, Vec b)
{
    return a.x * b.y - a.y * b.x;
}
inline double length(Vec v)
{
    return std::sqrt(dot(v, v));
}
inline Vec normalized(Vec v)
{
    double l = length(v);
    return l == 0.0 ? Vec{} : Vec{v.x / l, v.y / l};
}
inline Vec toVec(Point p)
{
    return {p.x, p.y};
}
inline Point toPoint(Vec v)
{
    return {static_cast<float>(v.x), static_cast<float>(v.y)};
}
inline Vec lerp(Vec a, Vec b, double t)
{
    return a + t * (b - a);
}

// The point at parameter t (0 = start, 1 = end).
inline Vec pointAt(const Segment& s, double t)
{
    Vec p0 = toVec(s.from);
    Vec p2 = toVec(s.to);
    if (s.kind == SegmentKind::Line)
    {
        return lerp(p0, p2, t);
    }
    Vec p1 = toVec(s.control);
    return lerp(lerp(p0, p1, t), lerp(p1, p2, t), t);
}

// The derivative at parameter t: the direction of travel, scaled by speed.
inline Vec tangentAt(const Segment& s, double t)
{
    Vec p0 = toVec(s.from);
    Vec p2 = toVec(s.to);
    if (s.kind == SegmentKind::Line)
    {
        return p2 - p0;
    }
    Vec p1 = toVec(s.control);
    return 2.0 * ((1.0 - t) * (p1 - p0) + t * (p2 - p1));
}

// The direction a segment leaves its start and arrives at its end. For a
// curve whose control point sits on an endpoint, the tangent there is zero,
// so the chord is used instead.
inline Vec startDirection(const Segment& s)
{
    Vec d = s.kind == SegmentKind::Line ? toVec(s.to) - toVec(s.from) : toVec(s.control) - toVec(s.from);
    return (d.x == 0.0 && d.y == 0.0) ? toVec(s.to) - toVec(s.from) : d;
}
inline Vec endDirection(const Segment& s)
{
    Vec d = s.kind == SegmentKind::Line ? toVec(s.to) - toVec(s.from) : toVec(s.to) - toVec(s.control);
    return (d.x == 0.0 && d.y == 0.0) ? toVec(s.to) - toVec(s.from) : d;
}

inline bool isDegenerate(const Segment& s)
{
    return s.from == s.to && (s.kind == SegmentKind::Line || s.control == s.from);
}

// The part of a segment between parameters t0 and t1, as a segment of its
// own. For a curve, the new control point is where the tangents at t0 and
// t1 meet: B(t0) + (t1 - t0)/2 * B'(t0).
inline Segment subSegment(const Segment& s, double t0, double t1)
{
    Segment piece;
    piece.kind = s.kind;
    piece.from = toPoint(pointAt(s, t0));
    piece.to = toPoint(pointAt(s, t1));
    if (s.kind == SegmentKind::Quadratic)
    {
        piece.control = toPoint(pointAt(s, t0) + (0.5 * (t1 - t0)) * tangentAt(s, t0));
    }
    return piece;
}

} // namespace osmium::text::geometry
