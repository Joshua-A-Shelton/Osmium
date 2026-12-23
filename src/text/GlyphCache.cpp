#include "text/GlyphCache.h"

#include "core/Log.h"
#include "text/CoverageRasterizer.h"
#include "text/Msdf.h"

#include <algorithm>
#include <cmath>

namespace osmium::text {

namespace {

// Printable ASCII: space to tilde.
constexpr char32_t firstAscii = U' ';
constexpr char32_t lastAscii = U'~';

} // namespace

CoverageGlyphCache::CoverageGlyphCache(const Typeface& typeface, uint32_t pageSize) : fonts(typeface), glyphAtlas(1, pageSize)
{
}

AtlasGlyph CoverageGlyphCache::glyph(GlyphId id, float pixelSize, uint32_t subpixel)
{
    return glyphOf({&fonts.font(), id, false}, pixelSize, subpixel);
}

AtlasGlyph CoverageGlyphCache::glyphOf(const Typeface::Face& face, float pixelSize, uint32_t subpixel)
{
    const Font& font = *face.font;
    GlyphId id = face.glyph;
    // One key from all four: the glyph, the size in 1/64 pixels, the step, and
    // which font.
    uint64_t size64 = static_cast<uint64_t>(std::lround(pixelSize * 64.0f));
    uint64_t key = uint64_t{id} | (size64 << 16) | (uint64_t{subpixel % subpixelSteps} << 48) |
                   (uint64_t{face.isFallback} << 56);
    if (auto found = glyphs.find(key); found != glyphs.end())
    {
        return found->second;
    }

    AtlasGlyph placed; // empty unless everything below works
    Result<Outline> outline = font.glyphOutline(id);
    if (outline)
    {
        float scale = pixelSize / font.metrics().unitsPerEm;
        float offset = static_cast<float>(subpixel % subpixelSteps) / subpixelSteps;
        Result<GlyphBitmap> bitmap = rasterizeCoverage(*outline, scale, offset);
        if (bitmap)
        {
            Result<AtlasGlyph> added =
                glyphAtlas.add(bitmap->width, bitmap->height, bitmap->left, bitmap->top, bitmap->coverage);
            if (added)
            {
                placed = *added;
            }
            else
            {
                logWarning("glyph {}: {}", id, added.error().message);
            }
        }
        else
        {
            logWarning("glyph {}: {}", id, bitmap.error().message);
        }
    }
    else
    {
        logWarning("glyph {}: {}", id, outline.error().message);
    }
    // Remembered even when empty, so a broken glyph is tried (and logged) once.
    glyphs.emplace(key, placed);
    return placed;
}

AtlasGlyph CoverageGlyphCache::characterGlyph(char32_t character, float pixelSize, uint32_t subpixel)
{
    if (character >= asciiCount)
    {
        return glyphOf(fonts.faceFor(character), pixelSize, subpixel);
    }
    // A handful of sizes at most: the editor's and the interface's.
    auto table = std::ranges::find(asciiTables, pixelSize, &AsciiTable::pixelSize);
    if (table == asciiTables.end())
    {
        asciiTables.push_back({pixelSize, {}});
        table = asciiTables.end() - 1;
    }
    std::optional<AtlasGlyph>& known = table->glyphs[character * subpixelSteps + subpixel % subpixelSteps];
    if (!known)
    {
        known = glyphOf(fonts.faceFor(character), pixelSize, subpixel);
    }
    return *known;
}

void CoverageGlyphCache::preloadAscii(float pixelSize)
{
    for (char32_t c = firstAscii; c <= lastAscii; ++c)
    {
        for (uint32_t step = 0; step < subpixelSteps; ++step)
        {
            glyphOf(fonts.faceFor(c), pixelSize, step);
        }
    }
}

void CoverageGlyphCache::clear()
{
    glyphs.clear();
    asciiTables.clear();
    glyphAtlas.clear();
}

void CoverageGlyphCache::setTypeface(const Typeface& newTypeface)
{
    fonts = newTypeface;
    clear();
}

MsdfGlyphCache::MsdfGlyphCache(const Font& sourceFont, float texelsPerEm, float range)
    : font(sourceFont), emTexels(texelsPerEm), distanceRange(range), glyphAtlas(4)
{
}

AtlasGlyph MsdfGlyphCache::glyph(GlyphId id)
{
    if (auto found = glyphs.find(id); found != glyphs.end())
    {
        return found->second;
    }
    AtlasGlyph placed;
    Result<Outline> outline = font.glyphOutline(id);
    if (outline)
    {
        float scale = emTexels / font.metrics().unitsPerEm;
        Result<DistanceFieldGlyph> field = generateMtsdf(*outline, scale, distanceRange);
        if (field)
        {
            Result<AtlasGlyph> added = glyphAtlas.add(field->width, field->height, field->left, field->top, field->rgba);
            if (added)
            {
                placed = *added;
            }
            else
            {
                logWarning("glyph {}: {}", id, added.error().message);
            }
        }
        else
        {
            logWarning("glyph {}: {}", id, field.error().message);
        }
    }
    else
    {
        logWarning("glyph {}: {}", id, outline.error().message);
    }
    glyphs.emplace(id, placed);
    return placed;
}

void MsdfGlyphCache::preloadAscii()
{
    for (char32_t c = firstAscii; c <= lastAscii; ++c)
    {
        glyph(font.glyphFor(c));
    }
}

} // namespace osmium::text
