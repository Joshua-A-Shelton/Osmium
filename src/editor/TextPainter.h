#pragma once

// Draws lines of monospace text as coverage-glyph quads (spec §10.4), for
// every part of the window that shows text: the file view, the status
// line, and later the rest. They share one glyph cache and one set of atlas
// textures, so a glyph is made and uploaded once however many places show
// it.

#include "core/Error.h"
#include "editor/AtlasTextures.h"
#include "render/Quad.h"
#include "render/Renderer.h"
#include "text/Font.h"
#include "text/GlyphCache.h"

#include <cstddef>
#include <string_view>

namespace osmium::editor {

// Sizes for one font size, in pixels.
struct LineMetrics
{
    float pixelSize;  // font size
    float lineHeight; // whole pixels, so lines sit on the pixel grid
    float baseline;   // from a line's top to its baseline, whole pixels
    float advance;    // one column (the font is monospace)
};

class TextPainter
{
public:
    TextPainter(const text::Font& font, render::Renderer& renderer);

    // `lineSpacing`: line height as a multiple of the font size.
    LineMetrics metrics(float pixelSize, float lineSpacing) const;

    // Makes the common characters at this size in one go, rather than a
    // few at a time as they first appear.
    void preloadAscii(float pixelSize);

    // The sizes in use may have changed: forgets the glyphs if there are many,
    // most likely of sizes that aren't needed any more. Not while drawing, and
    // every window must be drawn anew.
    void sizesChanged();

    // Draws one line of text (UTF-8, tabs expanded) with its first column
    // at x, skipping what lies outside [left, right). x is a double because
    // a long line scrolled sideways starts millions of pixels to the left.
    Result<void> drawLine(render::DrawList& list, std::string_view text, const LineMetrics& metrics,
                          size_t tabWidth, double x, float baseline, float left, float right, render::Color color,
                          uint16_t clip);

    // Queues the glyph images made since the last call for upload. Once
    // per frame, after everything is drawn.
    Result<void> upload();

private:
    const text::Font& font;
    text::CoverageGlyphCache glyphs;
    AtlasTextures textures;
};

} // namespace osmium::editor
