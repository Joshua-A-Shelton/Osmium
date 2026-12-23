// Osmium's one pipeline (spec §10.3): every rectangle on screen is an
// instance of this quad. Instance data comes from a structured buffer in
// Slag's resource heap, indexed by SV_InstanceID; there are no vertex
// buffers. The layout of PackedQuad must match render::Quad in Quad.h.

import slag;

struct PushConstants
{
    uint quads;          // resource heap slot: StructuredBuffer<PackedQuad>
    uint clips;          // resource heap slot: StructuredBuffer<uint2>
    float2 viewportSize; // in pixels
    uint linearOutput;   // 1: the target is an sRGB view, so output linear colors
    uint linearSampler;  // sampler heap slots
    uint pointSampler;
    float distanceFieldRange; // texels of distance an MTSDF texture spans
    uint firstQuad;      // added to the instance index (the overlay pass)
};

// QuadKind in Quad.h.
static const uint KindSolid = 0;
static const uint KindCoverageGlyph = 1;
static const uint KindDistanceField = 2;
static const uint KindImage = 3;
static const uint KindPicture = 4;
static const uint KindCorner = 5;

[[vk::push_constant]] ConstantBuffer<PushConstants> g_push;

// 32 bytes, as 8 words; Quad.h documents each field.
struct PackedQuad
{
    uint position;  // x | y << 16: signed, quarter pixels
    uint size;      // width | height << 16: quarter pixels
    uint uv0;       // u0 | v0 << 16: 0..65535 maps to 0..1
    uint uv1;       // u1 | v1 << 16
    uint color;     // RGBA8, r in the low byte, sRGB as authored
    uint slots;     // texture slot | clip index << 16
    uint style;     // kind | cornerRadius << 8 | reserved
    uint reserved;
};

struct VertexOutput
{
    float4 position : SV_Position;
    // This pixel's offset from the quad's center, in pixels: the rounded
    // rectangle's distance function is evaluated in this space.
    float2 local : LOCAL;
    nointerpolation float2 halfSize : HALF_SIZE;
    nointerpolation float radius : RADIUS;
    nointerpolation float4 color : COLOR;
    nointerpolation float4 clip : CLIP; // x0, y0, x1, y1 in pixels; x1 < x0 means no clip
    float2 uv : TEXCOORD;
    nointerpolation uint kind : KIND;
    nointerpolation uint texture : TEXTURE;
};

// The low and high 16 bits of a word, as unsigned or sign-extended values.
uint low16(uint word) { return word & 0xFFFF; }
uint high16(uint word) { return word >> 16; }
int lowSigned16(uint word) { return int(word << 16) >> 16; }
int highSigned16(uint word) { return int(word) >> 16; }

float4 unpackColor(uint packed)
{
    return float4(packed & 0xFF, (packed >> 8) & 0xFF, (packed >> 16) & 0xFF, packed >> 24) / 255.0;
}

[shader("vertex")]
VertexOutput vertexMain(uint vertex : SV_VertexID, uint instance : SV_InstanceID)
{
    StructuredBuffer<PackedQuad> quads = heapResource<StructuredBuffer<PackedQuad>>(g_push.quads);
    PackedQuad quad = quads[instance + g_push.firstQuad];

    float2 topLeft = float2(lowSigned16(quad.position), highSigned16(quad.position)) * 0.25;
    float2 size = float2(low16(quad.size), high16(quad.size)) * 0.25;
    float2 halfSize = size * 0.5;
    float2 center = topLeft + halfSize;

    // Two triangles (corners 0 1 2 and 0 2 3), as unit offsets from the center.
    const uint corners[6] = { 0, 1, 2, 0, 2, 3 };
    uint corner = corners[vertex];
    float2 direction = float2(corner == 1 || corner == 2 ? 1.0 : -1.0, corner >= 2 ? 1.0 : -1.0);

    // Grow solid quads by one pixel on every side. The GPU shades only
    // pixels whose centers are inside the triangles, so without this, pixels
    // that the rectangle only partly covers would never be shaded and its
    // edges couldn't be anti-aliased. The pixel shader trims the extra back
    // off. Glyph images already include their soft edges (and growing them
    // would read neighboring glyphs in the atlas), so they aren't grown.
    uint kind = quad.style & 0xFF;
    float grow = kind == KindSolid ? 1.0 : 0.0;
    float2 local = direction * (halfSize + grow);
    float2 pixel = center + local;

    // Texture coordinates: 16 bits each, 0..65535 for 0..1.
    float2 uv0 = float2(low16(quad.uv0), high16(quad.uv0)) / 65535.0;
    float2 uv1 = float2(low16(quad.uv1), high16(quad.uv1)) / 65535.0;
    float2 corner01 = direction * 0.5 + 0.5; // -1..1 to 0..1

    VertexOutput output;
    // Pixels (origin top-left, y down) to clip space (origin center, y up).
    output.position = float4(pixel.x / g_push.viewportSize.x * 2.0 - 1.0,
                             1.0 - pixel.y / g_push.viewportSize.y * 2.0, 0.0, 1.0);
    output.local = local;
    output.uv = lerp(uv0, uv1, corner01);
    output.kind = kind;
    output.texture = low16(quad.slots);
    output.halfSize = halfSize;
    output.radius = float((quad.style >> 8) & 0xFF);
    output.color = unpackColor(quad.color);

    uint clipIndex = high16(quad.slots);
    output.clip = float4(1.0, 1.0, 0.0, 0.0); // x1 < x0: no clip
    if (clipIndex != 0)
    {
        StructuredBuffer<uint2> clips = heapResource<StructuredBuffer<uint2>>(g_push.clips);
        uint2 clip = clips[clipIndex];
        output.clip = float4(lowSigned16(clip.x), highSigned16(clip.x), lowSigned16(clip.y), highSigned16(clip.y)) * 0.25;
    }
    return output;
}

// sRGB's transfer function, inverted: authored (sRGB) values to linear light.
float3 srgbToLinear(float3 c)
{
    return select(c <= 0.04045, c / 12.92, pow((c + 0.055) / 1.055, 2.4));
}

// Coverage of a solid quad, from the signed distance between this pixel
// and the rounded rectangle's edge: negative inside, positive outside. A
// radius of 0 gives a plain rectangle. Coverage fades over one pixel across
// the edge, which anti-aliases rounded corners and fractional edges alike.
float roundedRectCoverage(VertexOutput input)
{
    float radius = min(input.radius, min(input.halfSize.x, input.halfSize.y));
    float2 q = abs(input.local) - (input.halfSize - radius);
    float distance = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - radius;
    return saturate(0.5 - distance);
}

[shader("pixel")]
float4 pixelMain(VertexOutput input) : SV_Target
{
    float coverage;
    float3 rgb = input.color.rgb;
    if (input.kind == KindImage)
    {
        // Texels as they are, nearest one: an opaque copy of a frame.
        Texture2D<float4> image = heapResource<Texture2D<float4>>(nonUniform(input.texture));
        SamplerState nearest = heapSampler<SamplerState>(g_push.pointSampler);
        rgb *= image.Sample(nearest, input.uv).rgb;
        coverage = 1.0;
    }
    else if (input.kind == KindPicture)
    {
        Texture2D<float4> image = heapResource<Texture2D<float4>>(nonUniform(input.texture));
        SamplerState nearest = heapSampler<SamplerState>(g_push.pointSampler);
        float4 texel = image.Sample(nearest, input.uv);
        rgb *= texel.rgb;
        coverage = texel.a;
    }
    else if (input.kind == KindCorner)
    {
        // Outside the circle around the point where uv is 0.
        coverage = saturate(length(input.uv * input.halfSize * 2.0) - input.radius + 0.5);
    }
    else if (input.kind == KindCoverageGlyph)
    {
        // One texel per pixel, so the nearest texel is exactly this pixel's.
        Texture2D<float> atlas = heapResource<Texture2D<float>>(nonUniform(input.texture));
        SamplerState nearest = heapSampler<SamplerState>(g_push.pointSampler);
        coverage = atlas.Sample(nearest, input.uv);
    }
    else if (input.kind == KindDistanceField)
    {
        Texture2D<float4> atlas = heapResource<Texture2D<float4>>(nonUniform(input.texture));
        SamplerState filtered = heapSampler<SamplerState>(g_push.linearSampler);
        float4 field = atlas.Sample(filtered, input.uv);
        // How many screen pixels one texel of distance covers: the texture's
        // texels per unit of uv, over how far uv moves per screen pixel
        // (fwidth). Measured here, so it's right at any size.
        uint width, height;
        atlas.GetDimensions(width, height);
        float2 texelsPerPixel = fwidth(input.uv) * float2(width, height);
        float pixelsPerTexel = 1.0 / max(0.5 * (texelsPerPixel.x + texelsPerPixel.y), 1e-6);
        // The median of the three channels rebuilds sharp corners (Msdf.h).
        float median = max(min(field.r, field.g), min(max(field.r, field.g), field.b));
        // Stored 0..1 to a distance in texels, then pixels; the edge
        // fades over one pixel, centered on the outline.
        float distancePixels = (median - 0.5) * g_push.distanceFieldRange * pixelsPerTexel;
        coverage = saturate(distancePixels + 0.5);
    }
    else
    {
        coverage = roundedRectCoverage(input);
    }

    // Clipping zeroes the coverage rather than discarding the pixel: fwidth
    // above compares this pixel with its neighbors in a 2x2 block, which
    // isn't defined once a neighbor has been discarded. SV_Position in the
    // pixel shader is the pixel's center, in pixels.
    float2 pixel = input.position.xy;
    if (input.clip.z >= input.clip.x &&
        (pixel.x < input.clip.x || pixel.y < input.clip.y || pixel.x >= input.clip.z || pixel.y >= input.clip.w))
    {
        coverage = 0.0;
    }

    if (g_push.linearOutput != 0)
    {
        rgb = srgbToLinear(rgb); // the sRGB view converts back when writing
    }
    // Premultiplied alpha: the blend state adds color and keeps
    // (1 - alpha) of what was underneath.
    float alpha = input.color.a * coverage;
    return float4(rgb * alpha, alpha);
}
