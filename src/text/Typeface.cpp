#include "text/Typeface.h"

#include "core/Utf8.h"

#include <algorithm>
#include <string_view>

namespace osmium::text {

Typeface::Typeface(const Font& font, const Font* fallback) : mainFont(&font), fallbackFont(fallback)
{
    for (size_t c = 0; c < asciiAdvances.size(); ++c)
    {
        asciiAdvances[c] = measuredAdvance(static_cast<char32_t>(c));
    }
    asciiAdvances['\t'] = 4.0f * asciiAdvances[' '];
}

Typeface::Face Typeface::faceFor(char32_t character) const
{
    GlyphId glyph = mainFont->glyphFor(character);
    if (glyph == 0 && fallbackFont)
    {
        if (GlyphId other = fallbackFont->glyphFor(character); other != 0)
        {
            return {fallbackFont, other, true};
        }
    }
    return {mainFont, glyph, false};
}

float Typeface::measuredAdvance(char32_t character) const
{
    Face face = faceFor(character);
    return static_cast<float>(face.font->glyphMetrics(face.glyph).advanceWidth) /
           static_cast<float>(face.font->metrics().unitsPerEm);
}

float Typeface::advance(char32_t character) const
{
    return character < asciiAdvances.size() ? asciiAdvances[character] : measuredAdvance(character);
}

bool Typeface::isMonospace() const
{
    return std::ranges::all_of(std::string_view(" iW0."), [&](char c) {
        return asciiAdvances[static_cast<size_t>(c)] == asciiAdvances['m'];
    });
}

float Typeface::width(std::string_view text) const
{
    float width = 0;
    for (size_t offset = 0; offset < text.size();)
    {
        width += advance(decodeUtf8(text, offset));
    }
    return width;
}

size_t Typeface::offsetAt(std::string_view text, float x) const
{
    float left = 0;
    for (size_t offset = 0; offset < text.size();)
    {
        size_t start = offset;
        float width = advance(decodeUtf8(text, offset));
        if (x < left + width / 2.0f)
        {
            return start;
        }
        left += width;
    }
    return text.size();
}

} // namespace osmium::text
