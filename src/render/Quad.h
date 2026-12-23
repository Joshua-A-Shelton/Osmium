#pragma once

// What the renderer draws: a list of quads (spec §10.3). Every rectangle,
// rounded rectangle and, later, glyph on screen is one 32-byte Quad. The
// layout must match PackedQuad in shaders/Quad.slang exactly.
//
// Positions and sizes are in quarter pixels: 16 bits hold up to 8191.75
// pixels with a quarter-pixel step, enough for an 8K display and for
// placing glyphs between whole pixels.

#include <cstdint>
#include <span>
#include <vector>

namespace osmium::render {

// A color as authored (sRGB, like a hex code), each channel 0 to 1.
struct Color
{
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;
};

// What the pixel shader does with a quad.
enum class QuadKind : uint8_t
{
    Solid = 0,         // a filled rectangle, rounded if cornerRadius > 0
    CoverageGlyph = 1, // color times coverage read from an R8 texture, one texel per pixel
    DistanceField = 2, // a glyph drawn from an MTSDF texture, at any size
    Image = 3,         // an RGBA texture's texels times color, nearest texel (the magnifier)
    Picture = 4,       // the same with its opacity: RGB not multiplied by it, one texel per pixel
    Corner = 5,        // what's outside a quarter circle, for DrawList::roundCorners
};

struct Quad
{
    int16_t x = 0;        // left edge, quarter pixels (may be negative: partly off screen)
    int16_t y = 0;        // top edge, quarter pixels
    uint16_t width = 0;   // quarter pixels
    uint16_t height = 0;  // quarter pixels
    uint16_t u0 = 0;      // texture coordinates, 0..65535 for 0..1 (unused by Solid)
    uint16_t v0 = 0;
    uint16_t u1 = 0;
    uint16_t v1 = 0;
    uint32_t color = 0;   // RGBA8, r in the low byte, sRGB as authored
    uint16_t texture = 0; // resource heap slot of the texture; 0 = none
    uint16_t clip = 0;    // index into the draw list's clip rectangles; 0 = no clip
    QuadKind kind = QuadKind::Solid;
    uint8_t cornerRadius = 0; // whole pixels
    uint16_t reserved0 = 0;
    uint32_t reserved1 = 0;
};
static_assert(sizeof(Quad) == 32, "Quad must match PackedQuad in Quad.slang");

// A clip rectangle, in quarter pixels: x0, y0 inclusive, x1, y1 exclusive.
struct ClipRect
{
    int16_t x0 = 0;
    int16_t y0 = 0;
    int16_t x1 = 0;
    int16_t y1 = 0;
};
static_assert(sizeof(ClipRect) == 8, "ClipRect must match the uint2 the shader reads");

// Pixels (float) to quarter pixels, rounded to the nearest and clamped to
// what 16 bits can hold.
int16_t toQuarterPixels(float pixels);
uint16_t toQuarterPixelsUnsigned(float pixels);
uint32_t packColor(Color color);

// One frame's worth of quads, in drawing order (later quads draw on top).
// The UI fills it; the renderer uploads and draws it.
class DrawList
{
public:
    DrawList();

    // Empties the list, keeping its memory for the next frame.
    void clear();

    // A clip rectangle quads can refer to, in pixels. Returns its index.
    uint16_t addClip(float x, float y, float width, float height);

    // A filled rectangle in pixels (fractions allowed). cornerRadius in
    // whole pixels; clip is an index from addClip, or 0 for none.
    void addRect(float x, float y, float width, float height, Color color, uint8_t cornerRadius = 0,
                 uint16_t clip = 0);

    // A rectangle textured with part of `texture` (a resource heap slot),
    // from (u0, v0) to (u1, v1) in 0..1 across the texture, drawn as `kind`
    // (a glyph kind) in `color`.
    void addTextured(float x, float y, float width, float height, uint16_t texture, float u0, float v0, float u1,
                     float v1, QuadKind kind, Color color, uint16_t clip = 0);

    // Makes the corners of a window this big round, with everything drawn so
    // far, by making what's outside them see-through. `border`: the width of
    // the line around the window, which then follows the corners; 0 for none.
    // Nothing may be added after it.
    void roundCorners(float width, float height, uint8_t radius, uint8_t border, Color borderColor);
    // How many quads at the end of the list take away what's below them.
    uint32_t cutCount() const
    {
        return cuts;
    }

    std::span<const Quad> quads() const
    {
        return quadList;
    }
    // Index 0 is a placeholder, so that clip indices can be used directly.
    std::span<const ClipRect> clips() const
    {
        return clipList;
    }

private:
    std::vector<Quad> quadList;
    std::vector<ClipRect> clipList;
    uint32_t cuts = 0;
};

} // namespace osmium::render
