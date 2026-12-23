#pragma once

// Draws one window (spec §10.3, §10.5): its swapchain, and what each of its
// frames needs. Each frame's DrawList is one instanced draw of the quad
// pipeline. What windows have in common is the Renderer's.

#include "core/Error.h"
#include "platform/Platform.h"
#include "render/Quad.h"
#include "render/Renderer.h"

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>

namespace slag {
class Swapchain;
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

class WindowRenderer
{
public:
    // Creates what's needed to draw into `window`, sized `size`. It must go
    // before the window and the renderer do.
    static Result<std::unique_ptr<WindowRenderer>> create(Renderer& renderer,
                                                          const platform::NativeWindowHandle& window,
                                                          platform::PixelSize size);
    ~WindowRenderer();

    WindowRenderer(const WindowRenderer&) = delete;
    WindowRenderer& operator=(const WindowRenderer&) = delete;

    // Whether what's behind the window shows where nothing opaque is drawn. If
    // not, DrawList::roundCorners makes the corners black.
    bool isTransparent() const
    {
        return transparent;
    }

    // Shows a magnifier on every following frame, or none (nullopt). While
    // one is shown, frames are drawn into an offscreen texture first.
    void setMagnifier(std::optional<Magnifier> view)
    {
        magnifier = view;
    }

    // How long the GPU spent drawing the draw list in the window's most
    // recent frame that has finished, in nanoseconds (uploads and the
    // magnifier excluded); 0 until a frame has finished.
    uint64_t lastGpuDrawTime() const
    {
        return gpuDrawTime;
    }

    // Waits until the window can take a new frame, but no longer than
    // `limit`: true once it can, false if it's not ready yet (try again,
    // after handling events and other windows). If it still isn't after a
    // whole second, it's true all the same. To be called before a frame's
    // input is taken in, so that the frame shows the newest: waiting
    // afterwards makes it a refresh older.
    bool waitForFrame(std::chrono::milliseconds limit);

    // Clears to `clearColor`, draws `drawList` on top, and presents, at the
    // window's current pixel size (resizing the swapchain first if needed).
    Result<FrameOutcome> drawFrame(platform::PixelSize size, Color clearColor, const DrawList& drawList);

private:
    // Frames the CPU may record ahead of the GPU. Each one needs its own
    // command buffer and other buffers, because none can be reused until
    // the GPU is done with the frame that used them.
    static constexpr uint32_t framesInFlight = 2;

    struct Frame
    {
        slag::CommandBuffer* commandBuffer = nullptr;
        uint64_t lastUse = 0; // the renderer's number for the frame that used it last; 0 for none
        // A copy of the draw list, in CPU-written (Upload) memory the GPU
        // reads directly. Grown when a frame needs more room; never shrunk.
        slag::Buffer* quads = nullptr;
        uint32_t quadCapacity = 0;
        slag::Buffer* clips = nullptr;
        uint32_t clipCapacity = 0;
        // Texture updates on their way to the GPU.
        slag::Buffer* staging = nullptr;
        uint64_t stagingCapacity = 0;
        // Where the frame's two GPU timestamps are copied for the CPU.
        slag::Buffer* timestamps = nullptr;
        bool timestampsWritten = false;
    };

    explicit WindowRenderer(Renderer& shared)
        : renderer(shared)
    {}

    Result<void> resizeSwapchain(platform::PixelSize size);
    // Makes sure frame `index`'s buffers hold the draw list, then copies it in.
    // `overlay` is drawn after the draw list, in a pass of its own.
    Result<void> upload(uint32_t index, const DrawList& drawList, const DrawList& overlay);
    // Makes sure the offscreen texture exists at the swapchain's size.
    Result<void> prepareOffscreen();
    // Where its buffers and its offscreen texture are in the GPU's heap.
    uint32_t quadSlot(uint32_t frame) const;
    uint32_t clipSlot(uint32_t frame) const;
    uint32_t offscreenSlot() const;

    Renderer& renderer;
    std::optional<uint32_t> windowIndex; // which of those slots are its own
    slag::Swapchain* swapchain = nullptr;
    Frame frames[framesInFlight];
    uint32_t nextFrame = 0;

    platform::PixelSize swapchainSize;
    bool swapchainOutOfDate = false; // the OS says the swapchain no longer fits
    bool limitsFrameLatency = false; // the device can say when to start a frame
    bool readyForFrame = false;      // waited for already, and nothing presented since
    // When waitForFrame first found the window not ready, while it still isn't.
    std::optional<std::chrono::steady_clock::time_point> notReadySince;
    void* readySignal = nullptr; // Windows: what waitForFrame waits for

    // The magnifier: the frame is drawn into `offscreen`, which is copied to
    // the swapchain image and then read, enlarged, by the overlay's quads.
    std::optional<Magnifier> magnifier;
    DrawList overlay;
    slag::Texture* offscreen = nullptr;
    slag::AttachmentView* offscreenView = nullptr;
    slag::AttachmentView* offscreenSrgbView = nullptr;
    platform::PixelSize offscreenSize;

    // GPU timing: two timestamps per frame, around the draw.
    slag::QueryPool* timestampPool = nullptr;
    uint64_t timestampFrequency = 0; // ticks per second
    bool transparent = false;
    uint64_t gpuDrawTime = 0;
};

} // namespace osmium::render
