#include "editor/TextPainter.h"

#include "core/Utf8.h"
#include "editor/Document.h"

#include <cmath>

namespace osmium::editor {

namespace {

// In texels. The interface has few sizes, and its glyphs fit in a small page.
constexpr uint32_t textPage = 1024;
constexpr uint32_t interfacePage = 512;

} // namespace

TextPainter::TextPainter(const text::Typeface& typeface, Spacing textSpacing, render::Renderer& renderer)
    : spacing(textSpacing), glyphs(typeface, spacing == Spacing::Columns ? textPage : interfacePage),
      textures(renderer, render::TextureFormat::R8)
{
}

void TextPainter::setTypeface(const text::Typeface& typeface)
{
    glyphs.setTypeface(typeface);
}

float TextPainter::width(std::string_view text, const LineMetrics& m) const
{
    return glyphs.typeface().width(text) * m.pixelSize;
}

size_t TextPainter::offsetAt(std::string_view text, const LineMetrics& m, float x) const
{
    return glyphs.typeface().offsetAt(text, x / m.pixelSize);
}

LineMetrics TextPainter::metrics(float pixelSize, float lineSpacing) const
{
    LineMetrics m;
    m.pixelSize = pixelSize;
    const text::Font& font = glyphs.typeface().font();
    float unit = pixelSize / font.metrics().unitsPerEm; // font units to pixels
    m.lineHeight = std::round(pixelSize * lineSpacing);
    // Center the font's ascender-to-descender box in the line.
    float ascent = font.metrics().ascender * unit;
    float descent = -font.metrics().descender * unit;
    m.baseline = std::round((m.lineHeight - (ascent + descent)) / 2.0f + ascent);
    m.advance = glyphs.typeface().advance(U'0') * pixelSize; // as wide as any in a monospace font
    return m;
}

void TextPainter::preloadAscii(float pixelSize)
{
    glyphs.preloadAscii(pixelSize);
}

void TextPainter::sizesChanged()
{
    constexpr size_t manyPages = 4; // one is plenty at usual sizes
    if (glyphs.atlas().pageCount() > manyPages)
    {
        glyphs.clear(); // the textures are kept for the new pages
    }
}

Result<void> TextPainter::drawLine(render::DrawList& list, std::string_view text, const LineMetrics& m,
                                   size_t tabWidth, double x, float baseline, float left, float right,
                                   std::span<const ColorSpan> colors, uint16_t clip)
{
    auto colorAt = [&](size_t offset) { // called with ever larger ones
        while (offset >= colors.front().end && colors.size() > 1)
        {
            colors = colors.subspan(1);
        }
        return colors.front().color;
    };
    if (spacing == Spacing::Natural)
    {
        const text::Typeface& typeface = glyphs.typeface();
        double pen = x;
        for (size_t offset = 0; offset < text.size() && pen < right;)
        {
            render::Color color = colorAt(offset);
            char32_t c = decodeUtf8(text, offset);
            float width = typeface.advance(c) * m.pixelSize;
            if (c != U'\t' && pen + width + m.advance >= left)
            {
                if (Result<void> drawn = drawCharacter(list, c, m, static_cast<float>(pen), baseline, color, clip);
                    !drawn)
                {
                    return drawn;
                }
            }
            pen += width;
        }
        return {};
    }
    size_t column = 0;
    size_t offset = 0;
    while (offset < text.size())
    {
        // Placed by the same rule loading measured the widest line with.
        size_t start = offset;
        LineCharacter placed = nextCharacter(text, offset, column, tabWidth);
        column += placed.width;
        if (placed.character == U'\t' || placed.width == 0)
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
        if (Result<void> drawn = drawCharacter(list, placed.character, m, pen, baseline, colorAt(start), clip); !drawn)
        {
            return drawn;
        }
    }
    return {};
}

Result<void> TextPainter::drawCharacter(render::DrawList& list, char32_t character, const LineMetrics& m, float pen,
                                        float baseline, render::Color color, uint16_t clip)
{
    // Coverage glyphs (spec §10.4): made for the pen's position in
    // quarter pixels, then drawn at a whole pixel.
    float whole = std::floor(pen);
    uint32_t step = static_cast<uint32_t>((pen - whole) * text::subpixelSteps + 0.5f);
    if (step == text::subpixelSteps)
    {
        whole += 1.0f;
        step = 0;
    }
    text::AtlasGlyph glyph = glyphs.characterGlyph(character, m.pixelSize, step);
    if (glyph.width == 0)
    {
        return {}; // nothing to draw (a space)
    }
    Result<render::TextureSlot> slot = textures.slot(glyphs.atlas(), glyph.page);
    if (!slot)
    {
        return std::unexpected(slot.error());
    }
    float pageSize = static_cast<float>(glyphs.atlas().pageSize());
    list.addTextured(whole + static_cast<float>(glyph.left), baseline - static_cast<float>(glyph.top), glyph.width,
                     glyph.height, *slot, glyph.x / pageSize, glyph.y / pageSize, (glyph.x + glyph.width) / pageSize,
                     (glyph.y + glyph.height) / pageSize, render::QuadKind::CoverageGlyph, color, clip);
    return {};
}

Result<void> TextPainter::upload()
{
    return textures.upload(glyphs.atlas());
}

} // namespace osmium::editor
