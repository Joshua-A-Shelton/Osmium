#include "editor/TextPainter.h"

#include "editor/Document.h"

#include <cmath>

namespace osmium::editor {

TextPainter::TextPainter(const text::Font& sourceFont, render::Renderer& renderer)
    : font(sourceFont), glyphs(sourceFont), textures(renderer, render::TextureFormat::R8)
{
}

LineMetrics TextPainter::metrics(float pixelSize, float lineSpacing) const
{
    LineMetrics m;
    m.pixelSize = pixelSize;
    float unit = pixelSize / font.metrics().unitsPerEm; // font units to pixels
    m.lineHeight = std::round(pixelSize * lineSpacing);
    // Center the font's ascender-to-descender box in the line.
    float ascent = font.metrics().ascender * unit;
    float descent = -font.metrics().descender * unit;
    m.baseline = std::round((m.lineHeight - (ascent + descent)) / 2.0f + ascent);
    m.advance = font.glyphMetrics(font.glyphFor(U' ')).advanceWidth * unit;
    return m;
}

void TextPainter::preloadAscii(float pixelSize)
{
    glyphs.preloadAscii(pixelSize);
}

void TextPainter::sizesChanged()
{
    constexpr size_t manyPages = 4; // of 1 MB; one is plenty at usual sizes
    if (glyphs.atlas().pageCount() > manyPages)
    {
        glyphs.clear(); // the textures are kept for the new pages
    }
}

Result<void> TextPainter::drawLine(render::DrawList& list, std::string_view text, const LineMetrics& m,
                                   size_t tabWidth, double x, float baseline, float left, float right,
                                   render::Color color, uint16_t clip)
{
    float pageSize = static_cast<float>(glyphs.atlas().pageSize());
    size_t column = 0;
    size_t offset = 0;
    while (offset < text.size())
    {
        // Placed by the same rule loading measured the widest line with.
        LineCharacter placed = nextCharacter(text, offset, column, tabWidth);
        column += placed.width;
        char32_t c = placed.character;
        if (c == U'\t' || placed.width == 0)
        {
            continue; // nothing to draw
        }
        float pen = static_cast<float>(x + static_cast<double>(placed.column) * m.advance);
        if (pen >= right)
        {
            break;
        }
        if (pen + 2.0f * m.advance < left)
        {
            continue; // off to the left (with room for overhangs)
        }
        // Coverage glyphs (spec §10.4): made for the pen's position in
        // quarter pixels, then drawn at a whole pixel.
        float whole = std::floor(pen);
        uint32_t step = static_cast<uint32_t>((pen - whole) * text::subpixelSteps + 0.5f);
        if (step == text::subpixelSteps)
        {
            whole += 1.0f;
            step = 0;
        }
        text::AtlasGlyph glyph = glyphs.characterGlyph(c, m.pixelSize, step);
        if (glyph.width == 0)
        {
            continue; // nothing to draw (a space)
        }
        Result<render::TextureSlot> slot = textures.slot(glyphs.atlas(), glyph.page);
        if (!slot)
        {
            return std::unexpected(slot.error());
        }
        list.addTextured(whole + static_cast<float>(glyph.left), baseline - static_cast<float>(glyph.top),
                         glyph.width, glyph.height, *slot, glyph.x / pageSize, glyph.y / pageSize,
                         (glyph.x + glyph.width) / pageSize, (glyph.y + glyph.height) / pageSize,
                         render::QuadKind::CoverageGlyph, color, clip);
    }
    return {};
}

Result<void> TextPainter::upload()
{
    return textures.upload(glyphs.atlas());
}

} // namespace osmium::editor
