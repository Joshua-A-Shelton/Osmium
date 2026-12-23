#pragma once

// The part of rendering that all windows share (spec §10.3, §10.5): Slag's
// instance, device and queue, the pipelines, and the textures, so a glyph is
// uploaded once however many windows show it. Drawing a window is its
// WindowRenderer's.

#include "core/Error.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace slag {
class Instance;
class GraphicsDevice;
class CommandQueue;
class CommandBuffer;
class Semaphore;
class Pipeline;
class Buffer;
class Texture;
} // namespace slag

namespace osmium::render {

// Where colors are blended (open item 18, decided with the text comparison).
enum class BlendSpace
{
    // Colors go through unchanged and are blended as sRGB values, as in
    // browsers and most UI toolkits.
    Srgb,
    // The GPU blends in linear light: physically correct, and the target is
    // the swapchain's sRGB view, which converts back on write.
    Linear,
};

// Texel formats for createTexture.
enum class TextureFormat
{
    R8,    // one byte per texel (glyph coverage)
    Rgba8, // four bytes per texel (distance fields, images)
};

// A texture, named by its slot in the GPU's resource heap: the number a
// Quad's `texture` field holds.
using TextureSlot = uint16_t;

class Renderer
{
public:
    // Returned by pointer: WindowRenderers refer to it, so it's never copied
    // or moved.
    static Result<std::unique_ptr<Renderer>> create();
    ~Renderer(); // after every WindowRenderer

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    void setBlendSpace(BlendSpace space)
    {
        blendSpace = space;
    }
    BlendSpace currentBlendSpace() const
    {
        return blendSpace;
    }

    // The distance range (in texels) that distance-field glyphs were made
    // with: the shader needs it to turn stored values back into distances.
    void setDistanceFieldRange(float range)
    {
        distanceFieldRange = range;
    }

    // A width x height texture. Its texels are undefined until written with
    // updateTexture, so callers must only sample texels they've written.
    // Its slot stays valid for the renderer's lifetime (textures aren't
    // destroyed yet).
    Result<TextureSlot> createTexture(TextureFormat format, uint32_t width, uint32_t height);

    // Replaces a width x height rectangle of a texture, at (x, y), with
    // texels from `source`: `height` rows, each `rowBytes` apart, starting
    // at source[0]. Copied right away, so `source` may change afterwards;
    // the GPU gets the new texels at the start of the next frame, whichever
    // window that's for.
    Result<void> updateTexture(TextureSlot texture, uint32_t x, uint32_t y, uint32_t width, uint32_t height,
                               std::span<const uint8_t> source, size_t rowBytes);

private:
    friend class WindowRenderer;

    struct TextureEntry
    {
        slag::Texture* texture = nullptr;
        uint32_t bytesPerTexel = 0;
        uint32_t width = 0;
        uint32_t height = 0;
        bool readable = false; // in the ShaderRead layout (false: never written yet)
    };

    // A texture update waiting for the next frame: its texels are in
    // pendingTexels at `offset`, rows `rowPitch` apart, laid out as Slag's
    // buffer-to-texture copies require.
    struct PendingUpload
    {
        TextureSlot texture = 0;
        uint32_t x = 0;
        uint32_t y = 0;
        uint32_t width = 0;
        uint32_t height = 0;
        uint64_t offset = 0;
        uint32_t rowPitch = 0;
    };

    Renderer() = default;

    Result<void> createPipelines();
    // Records the pending texture updates, with the barriers around them,
    // into a frame's command buffer. `staging` is that frame's buffer to
    // copy them from, grown if it's too small.
    Result<void> recordTextureUploads(slag::CommandBuffer* commandBuffer, slag::Buffer*& staging,
                                      uint64_t& stagingCapacity);
    // Heap slots for a window's own buffers: windows are numbered from 0,
    // and a number is used again once its window is gone.
    std::optional<uint32_t> takeWindowIndex();
    void giveBackWindowIndex(uint32_t index);

    slag::Instance* instance = nullptr;
    slag::GraphicsDevice* device = nullptr;
    slag::CommandQueue* queue = nullptr; // the graphics queue; also presents
    // One pipeline per BlendSpace: their target formats differ (plain or
    // sRGB view of the swapchain image).
    slag::Pipeline* srgbPipeline = nullptr;
    slag::Pipeline* linearPipeline = nullptr;
    // The same, for quads that take away what's below them (DrawList::cutCount).
    slag::Pipeline* srgbCutPipeline = nullptr;
    slag::Pipeline* linearCutPipeline = nullptr;
    // Textures by slot: textures[slot - firstTextureSlot].
    std::vector<TextureEntry> textures;
    std::vector<PendingUpload> pendingUploads;
    std::vector<uint8_t> pendingTexels;
    // Counts the frames of all windows: frame N's submit signals N, so
    // waiting for a value means waiting for that frame's GPU work.
    slag::Semaphore* frameSemaphore = nullptr;
    uint64_t frameNumber = 0;
    std::vector<bool> windowIndexes; // which are in use

    BlendSpace blendSpace = BlendSpace::Srgb;
    float distanceFieldRange = 4.0f;
};

} // namespace osmium::render
