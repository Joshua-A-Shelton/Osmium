#pragma once

// Places rectangles in a fixed-size area, for glyph atlas pages (spec
// §10.4). It remembers only the "skyline": the top edge of everything
// placed so far, seen from below (y grows downwards, so "up" is the open
// space at larger y). A new rectangle goes where its top would be lowest,
// so the area fills from the top down with little wasted space, even when
// rectangles have mixed sizes.

#include <cstdint>
#include <optional>
#include <vector>

namespace osmium::text {

struct PackedRect
{
    uint32_t x = 0; // left edge
    uint32_t y = 0; // top edge (y grows downwards, as in a texture)
    uint32_t width = 0;
    uint32_t height = 0;
};

class SkylinePacker
{
public:
    SkylinePacker(uint32_t width, uint32_t height);

    // Finds room for a width x height rectangle and reserves it, or returns
    // nothing if it doesn't fit anywhere.
    std::optional<PackedRect> place(uint32_t width, uint32_t height);

    uint32_t width() const
    {
        return areaWidth;
    }
    uint32_t height() const
    {
        return areaHeight;
    }

private:
    // One horizontal stretch of the skyline: from x to x + width, filled
    // down to y (everything above y in this stretch is taken).
    struct Span
    {
        uint32_t x;
        uint32_t y;
        uint32_t width;
    };

    // Where a rectangle starting at span `index` would have its top: the
    // lowest point (largest y) of the skyline under it. Nothing if it would
    // stick out past the right edge or the bottom.
    std::optional<uint32_t> fit(size_t index, uint32_t width, uint32_t height) const;

    uint32_t areaWidth;
    uint32_t areaHeight;
    std::vector<Span> skyline; // left to right, covering the whole width
};

} // namespace osmium::text
