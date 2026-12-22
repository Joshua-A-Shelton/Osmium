#pragma once

// Overlap removal (spec §10.4): rewrites an outline whose contours overlap,
// like a glyph built from a backslash laid over a circle, into contours that
// trace only the outer boundary of the ink. A distance field needs this:
// otherwise edges buried inside other contours count as "the nearest edge"
// and dent the glyph where contours cross.

#include "text/Font.h"

namespace osmium::text {

// The outline's ink, as contours that don't overlap. Each kept edge has
// the ink on its right (TrueType's convention). An outline without overlaps
// comes back with the same edges. If the result can't be made into closed
// contours (a case this doesn't handle, such as edges lying exactly on top
// of each other), the outline is returned unchanged.
Outline removeOverlaps(const Outline& outline);

// How many times the outline winds around (x, y), in font units: nonzero
// means inside, by TrueType's (nonzero) filling rule.
int windingNumber(const Outline& outline, double x, double y);

} // namespace osmium::text
