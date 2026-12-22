#pragma once

// Glyph caches (spec §10.4): generate a glyph's image the first time it's
// asked for, put it in an atlas, and remember where. The ASCII glyphs can be
// generated up front (preloadAscii), so that the first text on screen
// doesn't wait for them.
//
// A cache refers to its Font, which must outlive it.

#include "core/Error.h"
#include "text/Font.h"
#include "text/GlyphAtlas.h"

#include <cstdint>
#include <unordered_map>

namespace osmium::text {

// How many horizontal positions per pixel coverage glyphs are made for.
constexpr uint32_t subpixelSteps = 4;

// Coverage-rasterized glyphs: one image per glyph, pixel size and subpixel
// position (an R8 atlas: one byte per texel).
class CoverageGlyphCache
{
public:
    explicit CoverageGlyphCache(const Font& font);

    // The glyph at `pixelSize` (pixels per em), rasterized for a pen whose
    // fractional x is subpixel / subpixelSteps. A glyph that can't be made
    // (a broken outline) comes back empty, after logging a warning once.
    AtlasGlyph glyph(GlyphId id, float pixelSize, uint32_t subpixel);

    // Every printable ASCII character at `pixelSize`, at every subpixel step.
    void preloadAscii(float pixelSize);

    GlyphAtlas& atlas()
    {
        return glyphAtlas;
    }

private:
    const Font& font;
    GlyphAtlas glyphAtlas;
    std::unordered_map<uint64_t, AtlasGlyph> glyphs;
};

// MTSDF glyphs: one image per glyph, at a fixed resolution, serving every
// size (an RGBA8 atlas).
class MsdfGlyphCache
{
public:
    // texelsPerEm: the field's resolution; range: the distances it spans,
    // in texels (see generateMtsdf).
    MsdfGlyphCache(const Font& font, float texelsPerEm = 32.0f, float range = 4.0f);

    // A glyph that can't be made comes back empty, after a warning.
    AtlasGlyph glyph(GlyphId id);

    void preloadAscii();

    float texelsPerEm() const
    {
        return emTexels;
    }
    float range() const
    {
        return distanceRange;
    }
    GlyphAtlas& atlas()
    {
        return glyphAtlas;
    }

private:
    const Font& font;
    float emTexels;
    float distanceRange;
    GlyphAtlas glyphAtlas;
    std::unordered_map<GlyphId, AtlasGlyph> glyphs;
};

} // namespace osmium::text
