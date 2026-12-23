#pragma once

// Glyph images packed into pages (spec §10.4): the CPU half of a glyph
// atlas. Each page is a square image that the renderer mirrors in a GPU
// texture; the atlas tracks which part of each page changed, so only that
// part is uploaded. Pages are added as they fill up; nothing is removed
// but everything at once.

#include "core/Error.h"
#include "text/SkylinePacker.h"

#include <cstdint>
#include <span>
#include <vector>

namespace osmium::text {

// Where a glyph's image is, and where to draw it.
struct AtlasGlyph
{
    uint16_t page = 0;
    uint16_t x = 0; // in texels, within the page
    uint16_t y = 0;
    uint16_t width = 0; // 0 for glyphs with no ink: nothing to draw
    uint16_t height = 0;
    // The image's top-left corner relative to the pen on the baseline, in
    // the image's own texels: `left` to the right, `top` upwards.
    int32_t left = 0;
    int32_t top = 0;
};

// The part of a page changed since the last upload, glyphs' padding
// included: x0, y0 inclusive, x1, y1 exclusive. Empty when x1 <= x0. Only
// texels inside some changed region are ever sampled, so a GPU copy of the
// page needs nothing else uploaded.
struct DirtyRegion
{
    uint32_t x0 = 0;
    uint32_t y0 = 0;
    uint32_t x1 = 0;
    uint32_t y1 = 0;

    bool empty() const
    {
        return x1 <= x0 || y1 <= y0;
    }
};

class GlyphAtlas
{
public:
    // bytesPerTexel: 1 for coverage, 4 for MTSDF. `padding` empty texels
    // are kept around every glyph, so that a GPU sampling near a glyph's
    // edge (linear filtering reads neighbors) never picks up another glyph.
    GlyphAtlas(uint32_t bytesPerTexel, uint32_t pageSize = 1024, uint32_t padding = 1);

    // Copies a width x height image (rows from the top, bytesPerTexel per
    // texel) into a page, adding a page if none has room.
    Result<AtlasGlyph> add(uint32_t width, uint32_t height, int32_t left, int32_t top,
                           std::span<const uint8_t> texels);

    uint32_t bytesPerTexel() const
    {
        return texelBytes;
    }
    uint32_t pageSize() const
    {
        return size;
    }
    size_t pageCount() const
    {
        return pages.size();
    }
    // A page's texels: pageSize() rows of pageSize() * bytesPerTexel() bytes.
    std::span<const uint8_t> pageTexels(size_t page) const
    {
        return pages[page].texels;
    }
    DirtyRegion dirtyRegion(size_t page) const
    {
        return pages[page].dirty;
    }
    // Call once the changed regions have been uploaded.
    void clearDirty();
    // Starts over. A new page's empty texels aren't marked as changed, so a GPU
    // copy of an old one can be used for it.
    void clear();
    // Texels taken by glyphs so far, padding included, across all pages.
    uint64_t usedTexels() const
    {
        return used;
    }

private:
    struct Page
    {
        SkylinePacker packer;
        std::vector<uint8_t> texels;
        DirtyRegion dirty;
    };

    void addPage();

    uint32_t texelBytes;
    uint32_t size;
    uint32_t padding;
    uint64_t used = 0;
    std::vector<Page> pages;
};

} // namespace osmium::text
