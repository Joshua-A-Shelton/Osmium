#pragma once

// The renderer (spec §10.3): owns Slag's instance, device, queue and the
// window's swapchain, and draws frames. In M0 a frame is only a clear to one
// color; quads and text come in M1.

#include "core/Error.h"
#include "platform/Platform.h"

#include <cstdint>
#include <memory>

namespace slag {
class Instance;
class GraphicsDevice;
class CommandQueue;
class CommandBuffer;
class Swapchain;
class Semaphore;
} // namespace slag

namespace osmium::render {

// A color as authored (sRGB, like a hex code), each channel 0 to 1.
struct Color
{
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;
};

// What drawFrame did.
enum class FrameOutcome
{
    Presented, // a frame is on its way to the screen
    Skipped,   // nothing to draw into (minimized)
    Retry,     // the swapchain had to be rebuilt first: call drawFrame again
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

    // Draws and presents one frame at the window's current pixel size,
    // resizing the swapchain first if the size changed.
    Result<FrameOutcome> drawFrame(platform::PixelSize size, Color clearColor);

private:
    Renderer() = default;

    Result<void> resizeSwapchain(platform::PixelSize size);

    // Frames the CPU may record ahead of the GPU. Each one needs its own
    // command buffer, because a buffer can't be reused until the GPU is done.
    static constexpr uint32_t framesInFlight = 2;

    slag::Instance* instance = nullptr;
    slag::GraphicsDevice* device = nullptr;
    slag::CommandQueue* queue = nullptr; // the graphics queue; also presents
    slag::Swapchain* swapchain = nullptr;
    slag::CommandBuffer* commandBuffers[framesInFlight] = {};
    // Counts finished frames: frame N's submit signals N, so waiting for a
    // value means waiting for that frame's GPU work.
    slag::Semaphore* frameSemaphore = nullptr;
    uint64_t frameNumber = 0;

    platform::PixelSize swapchainSize;
    bool swapchainOutOfDate = false; // the OS says the swapchain no longer fits
    bool limitsFrameLatency = false; // the device supports waitForNextFrame
};

} // namespace osmium::render
