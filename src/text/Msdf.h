#pragma once

// Our own multi-channel signed distance field generator (spec §10.4,
// method (a)), producing MTSDF: three MSDF channels plus a true signed
// distance in alpha.
//
// A plain signed distance field stores, per texel, the distance to the
// glyph's outline, and a shader rebuilds the edge where the interpolated
// distance crosses zero. That rounds off sharp corners, because distance
// near a corner is round. MSDF keeps corners by splitting the outline's
// edges among three channels (edge coloring): at a corner, the two edges
// meeting there go to different channels, each channel's field is
// straight-edged near the corner, and the shader takes the median of the
// three, which reproduces the corner. The alpha channel holds the ordinary
// (true) distance, used to clean up texels where the channels disagree,
// and later for effects such as outlines.

#include "core/Error.h"
#include "text/Font.h"

#include <cstdint>
#include <vector>

namespace osmium::text {

// Which of the R, G, B channels an edge contributes to.
enum EdgeChannels : uint8_t
{
    ChannelRed = 1,
    ChannelGreen = 2,
    ChannelBlue = 4,
    ChannelsCyan = ChannelGreen | ChannelBlue,
    ChannelsMagenta = ChannelRed | ChannelBlue,
    ChannelsYellow = ChannelRed | ChannelGreen,
    ChannelsWhite = ChannelRed | ChannelGreen | ChannelBlue,
};

struct ColoredSegment
{
    Segment segment;
    uint8_t channels = ChannelsWhite;
};

struct ColoredContour
{
    std::vector<ColoredSegment> segments;
};

// Assigns channels to the outline's edges so that at every corner the two
// edges meeting there share exactly one channel. Zero-length segments are
// dropped, and a contour with a single corner may have segments split to
// give it enough edges to color. Public so tools can draw the coloring.
std::vector<ColoredContour> colorEdges(const Outline& outline);

// A glyph's MTSDF: RGBA8 texels, 0.5 (128) on the outline, higher inside.
struct DistanceFieldGlyph
{
    uint32_t width = 0; // 0 for glyphs with no ink
    uint32_t height = 0;
    // Where the texel grid's top-left corner sits relative to the pen on the
    // baseline, in texels: `left` to the right of the pen, `top` above the
    // baseline. Unlike a coverage bitmap, the grid extends past the ink by
    // the distance range, so the field can fade out around it.
    int32_t left = 0;
    int32_t top = 0;
    // width * height * 4 bytes, row by row from the top: R, G, B, A.
    std::vector<uint8_t> rgba;
};

// Generates the MTSDF of `outline` (in font units) at `scale` texels per
// font unit. `range` is the span of distances the texels can represent, in
// texels: from -range/2 (stored as 0) to +range/2 (stored as 255).
Result<DistanceFieldGlyph> generateMtsdf(const Outline& outline, float scale, float range);

} // namespace osmium::text
