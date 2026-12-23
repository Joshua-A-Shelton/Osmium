#include "render/Quad.h"

#include <algorithm>

namespace osmium::render {

namespace {

// The nearest whole number. Done by hand because std::round and std::lround
// are calls into the C library, and each glyph needs 14 of these: with the
// calls, they were half the time it took to build a frame. `value` must fit
// an int, so clamp it first.
int nearest(float value)
{
    return static_cast<int>(value + (value < 0.0f ? -0.5f : 0.5f));
}

} // namespace

int16_t toQuarterPixels(float pixels)
{
    return static_cast<int16_t>(nearest(std::clamp(pixels * 4.0f, -32768.0f, 32767.0f)));
}

uint16_t toQuarterPixelsUnsigned(float pixels)
{
    return static_cast<uint16_t>(nearest(std::clamp(pixels * 4.0f, 0.0f, 65535.0f)));
}

uint32_t packColor(Color color)
{
    auto channel = [](float value) {
        return static_cast<uint32_t>(nearest(std::clamp(value, 0.0f, 1.0f) * 255.0f));
    };
    return channel(color.r) | (channel(color.g) << 8) | (channel(color.b) << 16) | (channel(color.a) << 24);
}

DrawList::DrawList()
{
    clipList.push_back({}); // index 0: "no clip"
}

void DrawList::clear()
{
    quadList.clear();
    clipList.resize(1);
    cuts = 0;
}

uint16_t DrawList::addClip(float x, float y, float width, float height)
{
    if (clipList.size() > 0xFFFF)
    {
        return 0; // out of indices: draw unclipped rather than fail
    }
    clipList.push_back({toQuarterPixels(x), toQuarterPixels(y), toQuarterPixels(x + width),
                        toQuarterPixels(y + height)});
    return static_cast<uint16_t>(clipList.size() - 1);
}

void DrawList::addRect(float x, float y, float width, float height, Color color, uint8_t cornerRadius,
                       uint16_t clip)
{
    Quad quad;
    quad.x = toQuarterPixels(x);
    quad.y = toQuarterPixels(y);
    quad.width = toQuarterPixelsUnsigned(width);
    quad.height = toQuarterPixelsUnsigned(height);
    quad.color = packColor(color);
    quad.clip = clip;
    quad.kind = QuadKind::Solid;
    quad.cornerRadius = cornerRadius;
    quadList.push_back(quad);
}

void DrawList::addTextured(float x, float y, float width, float height, uint16_t texture, float u0, float v0,
                           float u1, float v1, QuadKind kind, Color color, uint16_t clip)
{
    auto toUnit16 = [](float value) {
        return static_cast<uint16_t>(nearest(std::clamp(value, 0.0f, 1.0f) * 65535.0f));
    };
    Quad quad;
    // Each edge is rounded on its own (rather than the left edge and the
    // width), so the right and bottom edges land as close as possible too.
    quad.x = toQuarterPixels(x);
    quad.y = toQuarterPixels(y);
    quad.width = static_cast<uint16_t>(std::max(0, toQuarterPixels(x + width) - quad.x));
    quad.height = static_cast<uint16_t>(std::max(0, toQuarterPixels(y + height) - quad.y));
    quad.u0 = toUnit16(u0);
    quad.v0 = toUnit16(v0);
    quad.u1 = toUnit16(u1);
    quad.v1 = toUnit16(v1);
    quad.color = packColor(color);
    quad.texture = texture;
    quad.clip = clip;
    quad.kind = kind;
    quadList.push_back(quad);
}

void DrawList::roundCorners(float width, float height, uint8_t radius, uint8_t border, Color borderColor)
{
    // A square over each corner. Its texture coordinates are 0 at the
    // circle's center, which is the square's inner corner, and 1 at the
    // window's edges.
    float size = radius;
    auto addCorners = [&](uint8_t circle, Color color) {
        for (float right : {0.0f, 1.0f})
        {
            for (float bottom : {0.0f, 1.0f})
            {
                addTextured(right * (width - size), bottom * (height - size), size, size, 0, 1 - right, 1 - bottom,
                            right, bottom, QuadKind::Corner, color);
                quadList.back().cornerRadius = circle;
            }
        }
    };
    if (radius == 0)
    {
        return;
    }
    if (border > 0 && border < radius)
    {
        addCorners(static_cast<uint8_t>(radius - border), borderColor); // its outer edge is cut off next
    }
    addCorners(radius, {0, 0, 0, 1});
    cuts = 4;
}

} // namespace osmium::render
