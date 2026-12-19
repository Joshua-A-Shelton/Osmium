#include "render/Renderer.h"

#include "core/Log.h"

#include <slag/Slag.h>

#include <cstdint>
#include <format>

namespace osmium::render {

namespace {

// Slag reports validation problems and driver messages through this callback.
void onSlagMessage(const slag::DebugMessage& message, void*)
{
    switch (message.severity)
    {
    case slag::MessageSeverity::Info:
        break; // too noisy to print by default
    case slag::MessageSeverity::Warning:
        logWarning("slag: {}", message.text);
        break;
    case slag::MessageSeverity::Error:
        logError("slag: {}", message.text);
        break;
    }
}

slag::NativeWindow toSlag(const platform::NativeWindowHandle& handle)
{
    slag::NativeWindow window;
    switch (handle.system)
    {
    case platform::WindowSystem::Win32:
        window.kind = slag::WindowKind::Win32;
        break;
    case platform::WindowSystem::X11:
        window.kind = slag::WindowKind::Xlib;
        break;
    case platform::WindowSystem::Wayland:
        window.kind = slag::WindowKind::Wayland;
        break;
    }
    window.display = handle.display;
    window.window = handle.window;
    return window;
}

// How long to wait for the GPU before giving up on a frame (one second).
constexpr uint64_t gpuTimeoutNs = 1'000'000'000;

} // namespace

Result<std::unique_ptr<Renderer>> Renderer::create(const platform::NativeWindowHandle& window,
                                                   platform::PixelSize size)
{
    std::unique_ptr<Renderer> renderer(new Renderer());

    // --- Instance: picks the backend (Vulkan on Linux, D3D12 on Windows) ---
    slag::InstanceDesc instanceDesc;
    instanceDesc.applicationName = "Osmium";
    instanceDesc.messageCallback = onSlagMessage;
#if !defined(NDEBUG)
    // Debug builds also turn on the backend's own validation layers.
    instanceDesc.validationFlags = slag::ValidationFlags::Api;
    instanceDesc.validationFailureAction = slag::ValidationFailureAction::Continue;
#endif
    slag::Result<slag::Instance*> instance = slag::createInstance(instanceDesc);
    if (!instance)
    {
        return fail(ErrorCode::Graphics, "couldn't create a Slag instance");
    }
    renderer->instance = instance.value();

    // --- Device: the first one listed is Slag's preferred GPU ---
    if (renderer->instance->graphicsDevices().empty())
    {
        return fail(ErrorCode::Graphics, "no GPU meets Slag's requirements (see the messages above)");
    }
    renderer->device = renderer->instance->graphicsDevices()[0];
    if (!renderer->device->initialize({}))
    {
        renderer->device = nullptr; // not initialized, so the destructor mustn't shut it down
        return fail(ErrorCode::Graphics, "couldn't initialize the GPU");
    }
    logInfo("GPU: {}", renderer->device->info().name);
    renderer->queue = renderer->device->commandQueue(slag::CommandQueueType::Graphics);

    // --- Per-frame objects ---
    for (slag::CommandBuffer*& commandBuffer : renderer->commandBuffers)
    {
        slag::Result<slag::CommandBuffer*> created =
            renderer->device->createCommandBuffer({.queueType = slag::CommandQueueType::Graphics});
        if (!created)
        {
            return fail(ErrorCode::Graphics, "couldn't create a command buffer");
        }
        commandBuffer = created.value();
    }
    slag::Result<slag::Semaphore*> semaphore = renderer->device->createSemaphore({.debugName = "frames"});
    if (!semaphore)
    {
        return fail(ErrorCode::Graphics, "couldn't create the frame semaphore");
    }
    renderer->frameSemaphore = semaphore.value();

    // --- Swapchain ---
    // Two images and a frame latency of one keep input latency low: a frame
    // rendered now is on screen at the next refresh (spec §10.3).
    slag::Result<slag::Swapchain*> swapchain = renderer->device->createSwapchain({
        .window = toSlag(window),
        .queue = renderer->queue,
        .width = size.width,
        .height = size.height,
        .minImageCount = 2,
        .presentMode = slag::PresentMode::Fifo,
        .debugName = "window",
    });
    if (!swapchain)
    {
        return fail(ErrorCode::Graphics, "couldn't create the swapchain");
    }
    renderer->swapchain = swapchain.value();
    renderer->swapchainSize = size;
    renderer->limitsFrameLatency = renderer->device->capabilities().frameLatency;
    if (renderer->limitsFrameLatency)
    {
        renderer->swapchain->setMaxFrameLatency(1);
    }
    return renderer;
}

Renderer::~Renderer()
{
    // If create() failed partway, some members are still null; only destroy
    // what was actually created.
    if (device)
    {
        // Nothing may be destroyed while the GPU might still be using it.
        (void)queue->waitIdle();
        if (swapchain)
        {
            device->destroy(swapchain);
        }
        for (slag::CommandBuffer* commandBuffer : commandBuffers)
        {
            if (commandBuffer)
            {
                device->destroy(commandBuffer);
            }
        }
        if (frameSemaphore)
        {
            device->destroy(frameSemaphore);
        }
        device->shutdown();
    }
    slag::destroy(instance); // accepts null
}

Result<void> Renderer::resizeSwapchain(platform::PixelSize size)
{
    // Slag requires the GPU to be done with every swapchain image first.
    if (!queue->waitIdle())
    {
        return fail(ErrorCode::Graphics, "GPU wait failed before a resize");
    }
    if (!swapchain->resize(size.width, size.height))
    {
        return fail(ErrorCode::Graphics, std::format("couldn't resize the swapchain to {}x{}", size.width, size.height));
    }
    swapchainSize = size;
    swapchainOutOfDate = false;
    return {};
}

Result<FrameOutcome> Renderer::drawFrame(platform::PixelSize size, Color clearColor)
{
    if (size.width == 0 || size.height == 0)
    {
        return FrameOutcome::Skipped; // minimized: nothing to draw into
    }
    if (swapchainOutOfDate || size.width != swapchainSize.width || size.height != swapchainSize.height)
    {
        if (Result<void> resized = resizeSwapchain(size); !resized)
        {
            return std::unexpected(resized.error());
        }
    }

    // Where supported, sleep until the display can take a new frame, so the
    // frame we draw next shows the newest input.
    if (limitsFrameLatency)
    {
        (void)swapchain->waitForNextFrame(gpuTimeoutNs);
    }

    // --- 1. Get a swapchain image to draw into ---
    slag::Result<uint32_t> acquired = swapchain->acquire();
    if (acquired.status() == slag::Status::OutOfDate)
    {
        swapchainOutOfDate = true; // resize, then try this frame again
        return FrameOutcome::Retry;
    }
    if (!acquired)
    {
        return fail(ErrorCode::Graphics, "couldn't acquire a swapchain image");
    }
    uint32_t image = acquired.value();

    // --- 2. Wait until this frame's command buffer is free again ---
    // It was last used framesInFlight frames ago; that frame's submit
    // signals frameSemaphore with its frame number.
    if (frameNumber >= framesInFlight)
    {
        if (!frameSemaphore->wait(frameNumber - framesInFlight + 1, gpuTimeoutNs))
        {
            return fail(ErrorCode::Graphics, "timed out waiting for the GPU");
        }
    }
    slag::CommandBuffer* commandBuffer = commandBuffers[frameNumber % framesInFlight];

    // --- 3. Record: make the image a render target, clear it, make it presentable ---
    if (!commandBuffer->reset() || !commandBuffer->begin())
    {
        return fail(ErrorCode::Graphics, "couldn't start recording");
    }
    slag::Texture* target = swapchain->texture(image);
    // Undefined -> RenderTarget: the old contents are discarded, which is
    // fine because every frame redraws the whole window (spec §10.3).
    slag::TextureBarrier toRenderTarget = {
        .syncBefore = slag::BarrierSync::None,
        .syncAfter = slag::BarrierSync::RenderTarget,
        .accessAfter = slag::BarrierAccess::RenderTarget,
        .layoutBefore = slag::TextureLayout::Undefined,
        .layoutAfter = slag::TextureLayout::RenderTarget,
        .texture = target,
    };
    commandBuffer->barrier({}, {}, {&toRenderTarget, 1});

    // The plain (non-sRGB) view: the color's values are written unchanged.
    slag::ColorAttachment attachment = {
        .view = swapchain->attachmentView(image),
        .loadOp = slag::LoadOp::Clear,
        .storeOp = slag::StoreOp::Store,
        .clearValue = {.color = {clearColor.r, clearColor.g, clearColor.b, clearColor.a}},
    };
    commandBuffer->beginRendering({.colorAttachments = {&attachment, 1}});
    commandBuffer->endRendering(); // nothing drawn yet: the clear is the frame

    slag::TextureBarrier toPresent = {
        .syncBefore = slag::BarrierSync::RenderTarget,
        .syncAfter = slag::BarrierSync::None,
        .accessBefore = slag::BarrierAccess::RenderTarget,
        .accessAfter = slag::BarrierAccess::NoAccess,
        .layoutBefore = slag::TextureLayout::RenderTarget,
        .layoutAfter = slag::TextureLayout::Present,
        .texture = target,
    };
    commandBuffer->barrier({}, {}, {&toPresent, 1});
    if (!commandBuffer->end())
    {
        return fail(ErrorCode::Graphics, "couldn't finish recording");
    }

    // --- 4. Submit, signalling this frame's number when the GPU is done ---
    ++frameNumber;
    slag::SemaphoreValue done = {frameSemaphore, frameNumber};
    slag::CommandBuffer* submitted[] = {commandBuffer};
    slag::Swapchain* acquiredSwapchains[] = {swapchain};
    if (!queue->submit({.commandBuffers = submitted, .signals = {&done, 1}, .acquiredSwapchains = acquiredSwapchains}))
    {
        return fail(ErrorCode::Graphics, "submit failed");
    }

    // --- 5. Present ---
    slag::Result<void> presented = queue->present(swapchain, slag::PresentMode::Fifo);
    switch (presented.status())
    {
    case slag::Status::Ok:
    case slag::Status::Occluded: // hidden behind other windows: nothing to do
    case slag::Status::Timeout:
        return FrameOutcome::Presented;
    case slag::Status::Suboptimal:
    case slag::Status::OutOfDate:
        // This frame was shown, but the swapchain no longer fits the window:
        // resize before the next one.
        swapchainOutOfDate = true;
        return FrameOutcome::Presented;
    default:
        return fail(ErrorCode::Graphics, "present failed");
    }
}

} // namespace osmium::render
