// Osmium's entry point: creates the window and the renderer, then runs the
// main loop (spec §6.2). The loop sleeps until an event arrives and draws a
// frame only when something on screen changed, so an idle editor uses no CPU
// and no GPU (spec §1).

#include "core/Log.h"
#include "platform/Platform.h"
#include "render/Renderer.h"

#include <slag/native/D3D12Agility.h>

#include <cstdlib>
#include <memory>

// Windows only (expands to nothing elsewhere): tells D3D12 where the Agility
// SDK runtime that Slag needs is, in D3D12\ next to the executable.
#if defined(OSMIUM_AGILITY_SDK_VERSION)
SLAG_D3D12_AGILITY_SDK_EXPORTS(OSMIUM_AGILITY_SDK_VERSION, ".\\D3D12\\")
#endif

namespace {

// Placeholder background until themes exist (M3): #1E1F26.
constexpr osmium::render::Color backgroundColor = {0x1E / 255.0f, 0x1F / 255.0f, 0x26 / 255.0f, 1.0f};

// Everything the loop decides from events between two frames.
struct LoopState
{
    bool running = true;
    bool minimized = false;
    bool needsRedraw = true; // the first frame must be drawn for the window to appear
};

void handleEvent(const osmium::platform::Event& event, LoopState& state)
{
    using osmium::platform::EventType;
    switch (event.type)
    {
    case EventType::Quit:
        state.running = false;
        break;
    case EventType::Resized:
    case EventType::Exposed:
        state.needsRedraw = true;
        break;
    case EventType::Minimized:
        state.minimized = true;
        break;
    case EventType::Restored:
        state.minimized = false;
        state.needsRedraw = true;
        break;
    }
}

int run()
{
    using namespace osmium;

    Result<platform::Window> window = platform::Window::create({.title = "Osmium"});
    if (!window)
    {
        logError("{}", window.error().message);
        return EXIT_FAILURE;
    }
    Result<platform::NativeWindowHandle> handle = window->nativeHandle();
    if (!handle)
    {
        logError("{}", handle.error().message);
        return EXIT_FAILURE;
    }
    Result<std::unique_ptr<render::Renderer>> renderer = render::Renderer::create(*handle, window->pixelSize());
    if (!renderer)
    {
        logError("{}", renderer.error().message);
        return EXIT_FAILURE;
    }

    LoopState state;
    while (state.running)
    {
        // Draw only if something changed since the last frame. A Retry means
        // the swapchain had to be rebuilt first, so try once more right away.
        // Only once: if the window is still changing (e.g. mid-resize), the
        // next event brings us back here, instead of spinning in this loop.
        constexpr int maxAttempts = 2;
        for (int attempt = 0; attempt < maxAttempts && state.needsRedraw && !state.minimized; ++attempt)
        {
            Result<render::FrameOutcome> frame = (*renderer)->drawFrame(window->pixelSize(), backgroundColor);
            if (!frame)
            {
                logError("{}", frame.error().message);
                return EXIT_FAILURE;
            }
            state.needsRedraw = *frame == render::FrameOutcome::Retry;
        }

        // Sleep until something happens, then handle everything that's
        // waiting, so a burst of events (e.g. a resize drag) costs one frame.
        handleEvent(platform::waitEvent(), state);
        while (std::optional<platform::Event> event = platform::pollEvent())
        {
            handleEvent(*event, state);
        }
    }
    return EXIT_SUCCESS;
}

} // namespace

int main()
{
    if (osmium::Result<void> started = osmium::platform::initialize(); !started)
    {
        osmium::logError("{}", started.error().message);
        return EXIT_FAILURE;
    }
    // run() owns the window and the renderer, so both are destroyed before
    // the platform layer shuts down.
    int exitCode = run();
    osmium::platform::shutdown();
    return exitCode;
}
