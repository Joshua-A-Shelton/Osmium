#pragma once

// What text is drawn in: a font, and another one for the characters it
// doesn't have. Desktops' fonts have no ▸ or ●, for example. The fonts must
// outlive it.
//
// Widths here are of text whose characters follow each other by their own
// widths, as in menus and panels. They're in em: multiples of the font size.
// There's no kerning. Files' text is placed on a grid of columns instead
// (editor/Document.h).

#include "text/Font.h"

#include <array>
#include <cstddef>
#include <string_view>

namespace osmium::text {

class Typeface
{
public:
    explicit Typeface(const Font& font, const Font* fallback = nullptr);

    const Font& font() const
    {
        return *mainFont;
    }

    struct Face
    {
        const Font* font;
        GlyphId glyph;
        bool isFallback;
    };
    // Where a character's glyph is. If neither font has it, it's the main
    // font's .notdef.
    Face faceFor(char32_t character) const;

    float advance(char32_t character) const;
    bool isMonospace() const; // judged by a few letters

    // Of UTF-8 text without line breaks. A tab is as wide as four spaces.
    float width(std::string_view text) const;
    // The place between two characters that's nearest to `x`, which counts
    // from the text's start.
    size_t offsetAt(std::string_view text, float x) const;

private:
    float measuredAdvance(char32_t character) const;

    const Font* mainFont;
    const Font* fallbackFont;
    std::array<float, 128> asciiAdvances; // nearly all there is to measure
};

} // namespace osmium::text
