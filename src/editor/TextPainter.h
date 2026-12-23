#pragma once

// Draws lines of text as coverage-glyph quads (spec §10.4). There are two: one
// for files' text, which is on a grid of columns, and one for all the rest of
// the windows, where characters follow each other by their own widths. All
// that use the same one share a glyph cache and a set of atlas textures, so a
// glyph is made and uploaded once however many places show it.

#include "core/Error.h"
#include "editor/AtlasTextures.h"
#include "render/Quad.h"
#include "render/Renderer.h"
#include "text/GlyphCache.h"
#include "text/Typeface.h"

#include <cstddef>
#include <span>
#include <string_view>

namespace osmium::editor {

// Sizes for one font size, in pixels.
struct LineMetrics
{
    float pixelSize;  // font size
    float lineHeight; // whole pixels, so lines sit on the pixel grid
    float baseline;   // from a line's top to its baseline, whole pixels
    float advance;    // one column; or a digit's width, for the room around text
};

class TextPainter
{
public:
    enum class Spacing
    {
        Columns, // for monospace fonts
        Natural,
    };
    TextPainter(const text::Typeface& typeface, Spacing spacing, render::Renderer& renderer);

    // As for sizesChanged().
    void setTypeface(const text::Typeface& typeface);

    // `lineSpacing`: line height as a multiple of the font size.
    LineMetrics metrics(float pixelSize, float lineSpacing) const;

    // How wide text is with Spacing::Natural, in pixels, and the place between
    // two of its characters that's nearest to `x` from its start.
    float width(std::string_view text, const LineMetrics& metrics) const;
    size_t offsetAt(std::string_view text, const LineMetrics& metrics, float x) const;

    // Makes the common characters at this size in one go, rather than a
    // few at a time as they first appear.
    void preloadAscii(float pixelSize);

    // The sizes in use may have changed: forgets the glyphs if there are many,
    // most likely of sizes that aren't needed any more. Not while drawing, and
    // every window must be drawn anew.
    void sizesChanged();

    // Up to this byte of a text, from the one before, it has this color.
    struct ColorSpan
    {
        size_t end;
        render::Color color;
    };

    // Draws one line of text (UTF-8, tabs expanded, with Spacing::Natural
    // to four spaces) with its first column at x, skipping what lies outside [left, right). x is a double because
    // a long line scrolled sideways starts millions of pixels to the left.
    Result<void> drawLine(render::DrawList& list, std::string_view text, const LineMetrics& metrics,
                          size_t tabWidth, double x, float baseline, float left, float right, render::Color color,
                          uint16_t clip)
    {
        ColorSpan all = {text.size(), color};
        return drawLine(list, text, metrics, tabWidth, x, baseline, left, right, std::span(&all, 1), clip);
    }
    // The spans must reach the text's end.
    Result<void> drawLine(render::DrawList& list, std::string_view text, const LineMetrics& metrics,
                          size_t tabWidth, double x, float baseline, float left, float right,
                          std::span<const ColorSpan> colors, uint16_t clip);

    // Queues the glyph images made since the last call for upload. Once
    // per frame, after everything is drawn.
    Result<void> upload();

private:
    // Draws one character, unless it's outside [left, right).
    Result<void> drawCharacter(render::DrawList& list, char32_t character, const LineMetrics& metrics, float pen,
                               float baseline, render::Color color, uint16_t clip);

    const Spacing spacing;
    text::CoverageGlyphCache glyphs;
    AtlasTextures textures;
};

} // namespace osmium::editor
