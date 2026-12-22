#pragma once

// The renderer (spec §10.3): owns Slag's instance, device, queue and the
// window's swapchain, and draws each frame's DrawList with one instanced
// draw of the quad pipeline.

#include "core/Error.h"
#include "platform/Platform.h"
#include "render/Quad.h"

#include <chrono>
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
class Swapchain;
class Semaphore;
class Pipeline;
class Buffer;
class Texture;
class AttachmentView;
class QueryPool;
} // namespace slag

namespace osmium::render {

// What drawFrame did.
enum class FrameOutcome
{
    Presented, // a frame is on its way to the screen
    Skipped,   // nothing to draw into (minimized)
    Retry,     // the swapchain had to be rebuilt first: call drawFrame again
};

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

// An enlarged view of part of the finished frame, drawn on top of it: each
// pixel of the source rectangle becomes a zoom x zoom square, so the real
// pixels can be inspected (textlab's magnifier, spec §10.4).
struct Magnifier
{
    // The rectangle to enlarge, in whole pixels; must lie inside the window.
    uint32_t sourceX = 0;
    uint32_t sourceY = 0;
    uint32_t sourceWidth = 0;
    uint32_t sourceHeight = 0;
    // Where the enlarged view's top-left corner goes, in whole pixels.
    uint32_t x = 0;
    uint32_t y = 0;
    uint32_t zoom = 8;
};

class Renderer
{
public:
    // Creates everything needed to draw into `window`, sized `size`.
    // Returned by pointer: Slag objects are pointers to objects Slag owns,
    // and a Renderer is never copied or moved, so its address stays stable.
    static Result<std::unique_ptr<Renderer>> create(const platform::NativeWindowHandle& window,
                                                    platform::PixelSize size);
    ~Renderer();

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
    // the GPU gets the new texels at the start of the next drawFrame.
    Result<void> updateTexture(TextureSlot texture, uint32_t x, uint32_t y, uint32_t width, uint32_t height,
                               std::span<const uint8_t> source, size_t rowBytes);

    // Shows a magnifier on every following frame, or none (nullopt). While
    // one is shown, frames are drawn into an offscreen texture first.
    void setMagnifier(std::optional<Magnifier> view)
    {
        magnifier = view;
    }

    // How long the GPU spent drawing the draw list in the most recent frame
    // it has finished, in nanoseconds (uploads and the magnifier excluded);
    // 0 until a frame has finished.
    uint64_t lastGpuDrawTime() const
    {
        return gpuDrawTime;
    }

    // Waits until the window can take a new frame: true once it can, false
    // if it's not ready yet after a short while (try again, after handling
    // events). To be called before a frame's input is taken in, so that the
    // frame shows the newest: waiting afterwards makes it a refresh older.
    bool waitForFrame();

    // Clears to `clearColor`, draws `drawList` on top, and presents, at the
    // window's current pixel size (resizing the swapchain first if needed).
    Result<FrameOutcome> drawFrame(platform::PixelSize size, Color clearColor, const DrawList& drawList);

private:
    // Frames the CPU may record ahead of the GPU. Each one needs its own
    // command buffer and upload buffers, because neither can be reused
    // until the GPU is done with the frame that used them.
    static constexpr uint32_t framesInFlight = 2;

    // One frame's copy of the draw list, in CPU-written (Upload) memory the
    // GPU reads directly. Grown when a frame needs more room; never shrunk.
    struct FrameBuffers
    {
        slag::Buffer* quads = nullptr;
        uint32_t quadCapacity = 0;
        slag::Buffer* clips = nullptr;
        uint32_t clipCapacity = 0;
        // Texture updates on their way to the GPU.
        slag::Buffer* staging = nullptr;
        uint64_t stagingCapacity = 0;
        // Where this frame's two GPU timestamps are copied for the CPU.
        slag::Buffer* timestamps = nullptr;
        bool timestampsWritten = false;
    };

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
    Result<void> resizeSwapchain(platform::PixelSize size);
    // Makes sure frame `index`'s buffers hold the draw list, then copies it in.
    // `overlay` is drawn after the draw list, in a pass of its own.
    Result<void> upload(uint32_t index, const DrawList& drawList, const DrawList& overlay);
    // Makes sure the offscreen texture exists at the swapchain's size.
    Result<void> prepareOffscreen();
    // Puts frame `index`'s pending texture updates in its staging buffer and
    // records the copies (with the barriers around them) into commandBuffer.
    Result<void> recordTextureUploads(uint32_t index, slag::CommandBuffer* commandBuffer);

    slag::Instance* instance = nullptr;
    slag::GraphicsDevice* device = nullptr;
    slag::CommandQueue* queue = nullptr; // the graphics queue; also presents
    slag::Swapchain* swapchain = nullptr;
    slag::CommandBuffer* commandBuffers[framesInFlight] = {};
    FrameBuffers frameBuffers[framesInFlight];
    // One pipeline per BlendSpace: their target formats differ (plain or
    // sRGB view of the swapchain image).
    slag::Pipeline* srgbPipeline = nullptr;
    slag::Pipeline* linearPipeline = nullptr;
    // Textures by slot: textures[slot - firstTextureSlot].
    std::vector<TextureEntry> textures;
    std::vector<PendingUpload> pendingUploads;
    std::vector<uint8_t> pendingTexels;
    // Counts finished frames: frame N's submit signals N, so waiting for a
    // value means waiting for that frame's GPU work.
    slag::Semaphore* frameSemaphore = nullptr;
    uint64_t frameNumber = 0;

    platform::PixelSize swapchainSize;
    bool swapchainOutOfDate = false; // the OS says the swapchain no longer fits
    bool limitsFrameLatency = false; // the device can say when to start a frame
    bool readyForFrame = false;      // waited for already, and nothing presented since
    // When waitForFrame first found the window not ready, while it still isn't.
    std::optional<std::chrono::steady_clock::time_point> notReadySince;
    void* readySignal = nullptr; // Windows: what waitForFrame waits for
    BlendSpace blendSpace = BlendSpace::Srgb;
    float distanceFieldRange = 4.0f;

    // The magnifier: the frame is drawn into `offscreen`, which is copied to
    // the swapchain image and then read, enlarged, by the overlay's quads.
    std::optional<Magnifier> magnifier;
    DrawList overlay;
    slag::Texture* offscreen = nullptr;
    slag::AttachmentView* offscreenView = nullptr;
    slag::AttachmentView* offscreenSrgbView = nullptr;
    platform::PixelSize offscreenSize;

    // GPU timing: two timestamps per frame index, around the draw.
    slag::QueryPool* timestampPool = nullptr;
    uint64_t timestampFrequency = 0; // ticks per second
    uint64_t gpuDrawTime = 0;
};

} // namespace osmium::render
