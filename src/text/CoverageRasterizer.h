#pragma once

// Our own exact-coverage glyph rasterizer (spec §10.4, method (b)): turns a
// glyph outline into an 8-bit image where each pixel holds how much of its
// area the glyph covers. No hinting: the outline is drawn exactly as
// designed, scaled to the target size.

#include "core/Error.h"
#include "text/Font.h"

#include <cstdint>
#include <vector>

namespace osmium::text {

struct GlyphBitmap
{
    uint32_t width = 0;  // 0 for glyphs with no ink, like space
    uint32_t height = 0;
    // Where the bitmap sits relative to the pen position on the baseline,
    // in pixels: `left` to the right of the pen, `top` above the baseline.
    int32_t left = 0;
    int32_t top = 0;
    // width * height values, row by row from the top: 0 = empty, 255 = fully covered.
    std::vector<uint8_t> coverage;
};

// The largest bitmap side rasterizeCoverage will produce. A glyph that
// would be bigger (an absurd size, or a broken font's bounds) is refused.
constexpr uint32_t maxGlyphBitmapSide = 4096;

// Rasterizes `outline` (in font units) at `scale` pixels per font unit
// (pixel size / unitsPerEm), shifted right by `offsetX` pixels: the
// fractional part of the pen position, for subpixel placement.
Result<GlyphBitmap> rasterizeCoverage(const Outline& outline, float scale, float offsetX = 0.0f);

} // namespace osmium::text
