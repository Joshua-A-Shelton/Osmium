#pragma once

// Glyph caches (spec §10.4): generate a glyph's image the first time it's
// asked for, put it in an atlas, and remember where. The ASCII glyphs can be
// generated up front (preloadAscii), so that the first text on screen
// doesn't wait for them.
//
// A cache refers to its fonts, which must outlive it.

#include "core/Error.h"
#include "text/Font.h"
#include "text/GlyphAtlas.h"
#include "text/Typeface.h"

#include <array>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

namespace osmium::text {

// How many horizontal positions per pixel coverage glyphs are made for.
constexpr uint32_t subpixelSteps = 4;

// Coverage-rasterized glyphs: one image per glyph, pixel size and subpixel
// position (an R8 atlas: one byte per texel).
class CoverageGlyphCache
{
public:
    explicit CoverageGlyphCache(const Typeface& typeface, uint32_t pageSize = 1024);
    explicit CoverageGlyphCache(const Font& font) : CoverageGlyphCache(Typeface(font))
    {
    }

    // The glyph at `pixelSize` (pixels per em), rasterized for a pen whose
    // fractional x is subpixel / subpixelSteps. A glyph that can't be made
    // (a broken outline) comes back empty, after logging a warning once.
    AtlasGlyph glyph(GlyphId id, float pixelSize, uint32_t subpixel); // of the main font

    // The same for a character, by its code point. Quicker for ASCII, nearly
    // all of what a frame draws: found in a table, without the font's
    // character map or the hash map.
    AtlasGlyph characterGlyph(char32_t character, float pixelSize, uint32_t subpixel);

    // Every printable ASCII character at `pixelSize`, at every subpixel step.
    void preloadAscii(float pixelSize);

    // Forgets every glyph, for when other sizes are needed from now on. They
    // are all in other places afterwards.
    void clear();
    void setTypeface(const Typeface& newTypeface); // the same, with other fonts
    const Typeface& typeface() const
    {
        return fonts;
    }

    GlyphAtlas& atlas()
    {
        return glyphAtlas;
    }

private:
    AtlasGlyph glyphOf(const Typeface::Face& face, float pixelSize, uint32_t subpixel);

    Typeface fonts;
    GlyphAtlas glyphAtlas;
    std::unordered_map<uint64_t, AtlasGlyph> glyphs;

    // One table for each size in use; each entry is filled in when first
    // asked for.
    static constexpr size_t asciiCount = 128;
    struct AsciiTable
    {
        float pixelSize;
        std::array<std::optional<AtlasGlyph>, asciiCount * subpixelSteps> glyphs;
    };
    std::vector<AsciiTable> asciiTables;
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
