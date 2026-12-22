#include "text/SkylinePacker.h"

#include <algorithm>
#include <limits>

namespace osmium::text {

SkylinePacker::SkylinePacker(uint32_t width, uint32_t height) : areaWidth(width), areaHeight(height)
{
    skyline.push_back({0, 0, width}); // empty: the skyline is the top edge
}

std::optional<uint32_t> SkylinePacker::fit(size_t index, uint32_t width, uint32_t height) const
{
    uint32_t x = skyline[index].x;
    if (x + width > areaWidth)
    {
        return std::nullopt;
    }
    // Walk the spans the rectangle would cover; it must sit below the
    // lowest of them (the largest y), or it would overlap something.
    uint32_t y = 0;
    uint32_t covered = 0;
    for (size_t i = index; covered < width; ++i)
    {
        y = std::max(y, skyline[i].y);
        covered += skyline[i].width;
    }
    if (y + height > areaHeight)
    {
        return std::nullopt;
    }
    return y;
}

std::optional<PackedRect> SkylinePacker::place(uint32_t width, uint32_t height)
{
    if (width == 0 || height == 0)
    {
        return PackedRect{0, 0, width, height}; // takes no room
    }

    // Try starting the rectangle at each span's left edge. Prefer the
    // placement whose bottom ends highest (smallest y + height), so the
    // packing stays as flat as possible; on a tie, the narrower span
    // (filling a gap that fits snugly) wins.
    size_t bestIndex = skyline.size();
    uint32_t bestBottom = std::numeric_limits<uint32_t>::max();
    uint32_t bestWidth = std::numeric_limits<uint32_t>::max();
    uint32_t bestY = 0;
    for (size_t i = 0; i < skyline.size(); ++i)
    {
        std::optional<uint32_t> y = fit(i, width, height);
        if (!y)
        {
            continue;
        }
        uint32_t bottom = *y + height;
        if (bottom < bestBottom || (bottom == bestBottom && skyline[i].width < bestWidth))
        {
            bestIndex = i;
            bestBottom = bottom;
            bestWidth = skyline[i].width;
            bestY = *y;
        }
    }
    if (bestIndex == skyline.size())
    {
        return std::nullopt;
    }
    PackedRect rect = {skyline[bestIndex].x, bestY, width, height};

    // Update the skyline: a new span for the rectangle's bottom edge, which
    // swallows the spans it now covers (wholly or in part).
    Span added = {rect.x, bestBottom, width};
    size_t i = bestIndex;
    uint32_t end = rect.x + width;
    while (i < skyline.size() && skyline[i].x < end)
    {
        uint32_t spanEnd = skyline[i].x + skyline[i].width;
        if (spanEnd <= end)
        {
            skyline.erase(skyline.begin() + static_cast<std::ptrdiff_t>(i)); // covered completely
        }
        else
        {
            // Covered in part: keep what sticks out on the right.
            skyline[i].width = spanEnd - end;
            skyline[i].x = end;
            break;
        }
    }
    skyline.insert(skyline.begin() + static_cast<std::ptrdiff_t>(bestIndex), added);

    // Neighbouring spans at the same height are one span.
    for (size_t j = 0; j + 1 < skyline.size();)
    {
        if (skyline[j].y == skyline[j + 1].y)
        {
            skyline[j].width += skyline[j + 1].width;
            skyline.erase(skyline.begin() + static_cast<std::ptrdiff_t>(j + 1));
        }
        else
        {
            ++j;
        }
    }
    return rect;
}

} // namespace osmium::text
