#include "text/GlyphAtlas.h"

#include <algorithm>
#include <cstring>
#include <format>

namespace osmium::text {

GlyphAtlas::GlyphAtlas(uint32_t bytesPerTexel, uint32_t pageSize, uint32_t paddingTexels)
    : texelBytes(bytesPerTexel), size(pageSize), padding(paddingTexels)
{
}

void GlyphAtlas::addPage()
{
    // Starts zeroed: empty coverage, and "far outside" for distance fields.
    pages.push_back({SkylinePacker(size, size), std::vector<uint8_t>(static_cast<size_t>(size) * size * texelBytes, 0),
                     {}});
}

Result<AtlasGlyph> GlyphAtlas::add(uint32_t width, uint32_t height, int32_t left, int32_t top,
                                   std::span<const uint8_t> texels)
{
    AtlasGlyph glyph;
    glyph.left = left;
    glyph.top = top;
    if (width == 0 || height == 0)
    {
        return glyph; // no ink, no room needed
    }
    if (texels.size() != static_cast<size_t>(width) * height * texelBytes)
    {
        return fail(ErrorCode::InvalidData, "glyph image size doesn't match its dimensions");
    }
    // Padding on every side; the glyph sits inside it.
    uint32_t paddedWidth = width + 2 * padding;
    uint32_t paddedHeight = height + 2 * padding;
    if (paddedWidth > size || paddedHeight > size)
    {
        return fail(ErrorCode::InvalidData,
                    std::format("a {}x{} glyph doesn't fit in a {}x{} atlas page", width, height, size, size));
    }

    // Try the newest page first; the older ones are (nearly) full.
    std::optional<PackedRect> rect;
    if (!pages.empty())
    {
        rect = pages.back().packer.place(paddedWidth, paddedHeight);
    }
    if (!rect)
    {
        addPage();
        rect = pages.back().packer.place(paddedWidth, paddedHeight);
    }
    Page& page = pages.back();
    used += uint64_t{paddedWidth} * paddedHeight;
    glyph.page = static_cast<uint16_t>(pages.size() - 1);
    glyph.x = static_cast<uint16_t>(rect->x + padding);
    glyph.y = static_cast<uint16_t>(rect->y + padding);
    glyph.width = static_cast<uint16_t>(width);
    glyph.height = static_cast<uint16_t>(height);

    // Copy the image in, row by row.
    size_t rowBytes = static_cast<size_t>(width) * texelBytes;
    for (uint32_t row = 0; row < height; ++row)
    {
        size_t to = (static_cast<size_t>(glyph.y + row) * size + glyph.x) * texelBytes;
        std::memcpy(&page.texels[to], &texels[row * rowBytes], rowBytes);
    }

    // Grow the page's changed region to include this glyph and its padding:
    // the padding is sampled too (linear filtering at the glyph's edge), so
    // it must reach the GPU even though it's only zeros.
    uint32_t x0 = rect->x;
    uint32_t y0 = rect->y;
    uint32_t x1 = rect->x + paddedWidth;
    uint32_t y1 = rect->y + paddedHeight;
    DirtyRegion& dirty = page.dirty;
    if (dirty.empty())
    {
        dirty = {x0, y0, x1, y1};
    }
    else
    {
        dirty.x0 = std::min(dirty.x0, x0);
        dirty.y0 = std::min(dirty.y0, y0);
        dirty.x1 = std::max(dirty.x1, x1);
        dirty.y1 = std::max(dirty.y1, y1);
    }
    return glyph;
}

void GlyphAtlas::clear()
{
    pages.clear();
    used = 0;
}

void GlyphAtlas::clearDirty()
{
    for (Page& page : pages)
    {
        page.dirty = {};
    }
}

} // namespace osmium::text
