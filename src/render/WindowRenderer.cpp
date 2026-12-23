#include "render/WindowRenderer.h"

#include "render/RendererInternal.h"

#include <slag/Slag.h>

#if defined(_WIN32)
#include <slag/native/D3D12.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>

namespace osmium::render {

namespace {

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

// waitForFrame: after how long to draw even so.
constexpr std::chrono::seconds frameWaitLimit{1};

// What the quad shader reads from push constants: must match
// PushConstants in shaders/Quad.slang.
struct QuadPushConstants
{
    uint32_t quads;
    uint32_t clips;
    float viewportWidth;
    float viewportHeight;
    uint32_t linearOutput;
    uint32_t linearSampler;
    uint32_t pointSampler;
    float distanceFieldRange;
    uint32_t firstQuad; // the overlay's quads follow the draw list's in one buffer
};

} // namespace

Result<std::unique_ptr<WindowRenderer>> WindowRenderer::create(Renderer& renderer,
                                                               const platform::NativeWindowHandle& window,
                                                               platform::PixelSize size)
{
    std::unique_ptr<WindowRenderer> created(new WindowRenderer(renderer));
    slag::GraphicsDevice* device = renderer.device;
    created->windowIndex = renderer.takeWindowIndex();
    if (!created->windowIndex)
    {
        return fail(ErrorCode::Graphics, "too many windows");
    }

    // --- What each frame needs ---
    // GPU timing: each frame writes a timestamp before and after its draw,
    // and copies them into a small CPU-readable buffer of its own.
    slag::Result<slag::QueryPool*> pool = device->createQueryPool(
        {.type = slag::QueryType::Timestamp, .count = 2 * framesInFlight, .debugName = "frame timestamps"});
    if (!pool)
    {
        return fail(ErrorCode::Graphics, "couldn't create the timestamp pool");
    }
    created->timestampPool = pool.value();
    created->timestampFrequency = renderer.queue->timestampFrequency();
    for (Frame& frame : created->frames)
    {
        slag::Result<slag::CommandBuffer*> commandBuffer =
            device->createCommandBuffer({.queueType = slag::CommandQueueType::Graphics});
        if (!commandBuffer)
        {
            return fail(ErrorCode::Graphics, "couldn't create a command buffer");
        }
        frame.commandBuffer = commandBuffer.value();
        slag::Result<slag::Buffer*> timestamps = device->createBuffer({
            .size = 2 * sizeof(uint64_t),
            .placement = slag::Placement::automatic(slag::MemoryKind::Readback),
            .debugName = "frame timestamps",
        });
        if (!timestamps)
        {
            return fail(ErrorCode::Graphics, "couldn't create the timestamp buffer");
        }
        frame.timestamps = timestamps.value();
    }

    // --- Swapchain ---
    // Two images and a frame latency of one keep input latency low: a frame
    // rendered now is on screen at the next refresh (spec §10.3).
    created->transparent = window.transparent && device->supportsTransparentSwapchain(toSlag(window));
    slag::Result<slag::Swapchain*> swapchain = device->createSwapchain({
        .window = toSlag(window),
        .queue = renderer.queue,
        .width = size.width,
        .height = size.height,
        .minImageCount = 2,
        .format = swapchainFormat,
        .presentMode = slag::PresentMode::Fifo,
        .transparent = created->transparent,
        .debugName = "window",
    });
    if (!swapchain)
    {
        return fail(ErrorCode::Graphics, "couldn't create the swapchain");
    }
    created->swapchain = swapchain.value();
    created->swapchainSize = size;
    created->limitsFrameLatency = device->capabilities().frameLatency;
    if (created->limitsFrameLatency)
    {
        created->swapchain->setMaxFrameLatency(1);
#if defined(_WIN32)
        created->readySignal = slag::d3d12::native(created->swapchain)->GetFrameLatencyWaitableObject();
#endif
    }
    return created;
}

WindowRenderer::~WindowRenderer()
{
    // If create() failed partway, some members are still null; only destroy
    // what was actually created.
    slag::GraphicsDevice* device = renderer.device;
    // Nothing may be destroyed while the GPU might still be using it.
    (void)renderer.queue->waitIdle();
#if defined(_WIN32)
    if (readySignal)
    {
        CloseHandle(readySignal);
    }
#endif
    if (swapchain)
    {
        device->destroy(swapchain);
    }
    for (Frame& frame : frames)
    {
        for (slag::Buffer* buffer : {frame.quads, frame.clips, frame.staging, frame.timestamps})
        {
            if (buffer)
            {
                device->destroy(buffer);
            }
        }
        if (frame.commandBuffer)
        {
            device->destroy(frame.commandBuffer);
        }
    }
    for (slag::AttachmentView* view : {offscreenView, offscreenSrgbView})
    {
        if (view)
        {
            device->destroy(view);
        }
    }
    if (offscreen)
    {
        device->destroy(offscreen);
    }
    if (timestampPool)
    {
        device->destroy(timestampPool);
    }
    if (windowIndex)
    {
        renderer.giveBackWindowIndex(*windowIndex);
    }
}

uint32_t WindowRenderer::quadSlot(uint32_t frame) const
{
    return firstWindowSlot + *windowIndex * slotsPerWindow + frame * 2;
}

uint32_t WindowRenderer::clipSlot(uint32_t frame) const
{
    return quadSlot(frame) + 1;
}

uint32_t WindowRenderer::offscreenSlot() const
{
    return quadSlot(framesInFlight);
}

Result<void> WindowRenderer::resizeSwapchain(platform::PixelSize size)
{
    // Slag requires the GPU to be done with every swapchain image first.
    if (!renderer.queue->waitIdle())
    {
        return fail(ErrorCode::Graphics, "GPU wait failed before a resize");
    }
    if (!swapchain->resize(size.width, size.height))
    {
        return fail(ErrorCode::Graphics,
                    std::format("couldn't resize the swapchain to {}x{}", size.width, size.height));
    }
    swapchainSize = size;
    swapchainOutOfDate = false;
    return {};
}

Result<void> WindowRenderer::upload(uint32_t index, const DrawList& drawList, const DrawList& overlayList)
{
    Frame& frame = frames[index];
    std::span<const Quad> quads = drawList.quads();
    std::span<const ClipRect> clips = drawList.clips();
    std::span<const Quad> overlayQuads = overlayList.quads(); // unclipped

    // Grow a buffer that's too small: double it (or more), so a draw list
    // that grows a little each frame doesn't reallocate every frame. It is
    // safe to destroy the old buffer right away: drawFrame has already
    // waited for the last frame that used this index.
    auto ensureCapacity = [&](slag::Buffer*& buffer, uint32_t& capacity, size_t needed, uint32_t stride, uint32_t slot,
                              const char* name) -> Result<void> {
        if (needed <= capacity)
        {
            return {};
        }
        uint32_t newCapacity = std::max({static_cast<uint32_t>(needed), capacity * 2, 256u});
        if (buffer)
        {
            renderer.device->destroy(buffer);
            buffer = nullptr;
            capacity = 0;
        }
        slag::Result<slag::Buffer*> created = renderer.device->createBuffer({
            .size = uint64_t{newCapacity} * stride,
            .placement = slag::Placement::automatic(slag::MemoryKind::Upload),
            .debugName = name,
        });
        if (!created)
        {
            return fail(ErrorCode::Graphics,
                        std::format("couldn't allocate {} bytes for {}", newCapacity * stride, name));
        }
        buffer = created.value();
        capacity = newCapacity;
        // Point this frame's heap slot at the new buffer. Only this frame
        // index uses the slot, and its last use is finished.
        renderer.device->writeStructuredBuffer(slot, {.buffer = buffer, .count = capacity, .stride = stride});
        return {};
    };

    if (Result<void> grown = ensureCapacity(frame.quads, frame.quadCapacity, quads.size() + overlayQuads.size(),
                                            sizeof(Quad), quadSlot(index), "quads");
        !grown)
    {
        return grown;
    }
    if (Result<void> grown = ensureCapacity(frame.clips, frame.clipCapacity, clips.size(), sizeof(ClipRect),
                                            clipSlot(index), "clip rects");
        !grown)
    {
        return grown;
    }

    // Upload memory is mapped for the buffer's whole life: a plain memcpy
    // writes straight into what the GPU will read.
    // An empty list may have no buffer yet (nothing was ever needed).
    // (memcpy mustn't be given an empty list's null pointer, either.)
    if (!quads.empty())
    {
        std::memcpy(frame.quads->mappedData(), quads.data(), quads.size_bytes());
    }
    if (!overlayQuads.empty())
    {
        std::memcpy(static_cast<uint8_t*>(frame.quads->mappedData()) + quads.size_bytes(), overlayQuads.data(),
                    overlayQuads.size_bytes());
    }
    if (!clips.empty())
    {
        std::memcpy(frame.clips->mappedData(), clips.data(), clips.size_bytes());
    }
    return {};
}

Result<void> WindowRenderer::prepareOffscreen()
{
    if (offscreen && offscreenSize.width == swapchainSize.width && offscreenSize.height == swapchainSize.height)
    {
        return {};
    }
    // The old one may still be in use by frames in flight.
    if (offscreen)
    {
        (void)renderer.queue->waitIdle();
        renderer.device->destroy(offscreenView);
        renderer.device->destroy(offscreenSrgbView);
        renderer.device->destroy(offscreen);
        offscreen = nullptr;
        offscreenView = offscreenSrgbView = nullptr;
    }
    // The swapchain's format, so it can be copied to the swapchain image;
    // and an sRGB view, so Linear blending renders into it as it does into
    // the swapchain.
    const slag::PixelFormat castable[] = {swapchainSrgbFormat};
    slag::Result<slag::Texture*> texture = renderer.device->createTexture2D({
        .format = swapchainFormat,
        .width = swapchainSize.width,
        .height = swapchainSize.height,
        .usage = slag::TextureUsage::RenderTarget,
        .castableFormats = castable,
        .placement = slag::Placement::automatic(slag::MemoryKind::GpuOnly),
        .debugName = "offscreen frame",
    });
    if (!texture)
    {
        return fail(ErrorCode::Graphics, "couldn't create the offscreen frame");
    }
    offscreen = texture.value();
    slag::Result<slag::AttachmentView*> view = renderer.device->createAttachmentView({.texture = offscreen});
    slag::Result<slag::AttachmentView*> srgbView =
        renderer.device->createAttachmentView({.texture = offscreen, .format = swapchainSrgbFormat});
    if (!view || !srgbView)
    {
        return fail(ErrorCode::Graphics, "couldn't create the offscreen frame's views");
    }
    offscreenView = view.value();
    offscreenSrgbView = srgbView.value();
    renderer.device->writeTexture(offscreenSlot(), {.texture = offscreen});
    offscreenSize = swapchainSize;
    return {};
}

bool WindowRenderer::waitForFrame(std::chrono::milliseconds limit)
{
    // One wait for each present. On Windows the signal is used up by the
    // wait, so if no frame came of it (Retry), a second wait would find none.
    if (!limitsFrameLatency || readyForFrame)
    {
        return true;
    }
#if defined(_WIN32)
    // The system's own signal, rather than Slag's waitForNextFrame. That one
    // goes on to wait until the last frame has been shown, which with several
    // windows can take four refreshes (spec §10.5).
    readyForFrame = WaitForSingleObject(readySignal, static_cast<DWORD>(limit.count())) == WAIT_OBJECT_0;
#else
    // Any error but a timeout isn't about waiting; drawFrame will report it.
    readyForFrame =
        swapchain->waitForNextFrame(std::chrono::nanoseconds(limit).count()).status() != slag::Status::Timeout;
#endif
    if (readyForFrame)
    {
        notReadySince.reset();
        return true;
    }
    auto now = std::chrono::steady_clock::now();
    if (!notReadySince)
    {
        notReadySince = now;
    }
    if (now - *notReadySince < frameWaitLimit)
    {
        return false;
    }
    notReadySince.reset();
    return true;
}

Result<FrameOutcome> WindowRenderer::drawFrame(platform::PixelSize size, Color clearColor, const DrawList& drawList)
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

    // --- 2. Wait until this frame's command buffer and other buffers are free ---
    // They were last used framesInFlight of this window's frames ago; that
    // frame's submit signals frameSemaphore with its number.
    uint32_t index = nextFrame;
    Frame& frame = frames[index];
    if (frame.lastUse > 0 && !renderer.frameSemaphore->wait(frame.lastUse, gpuTimeoutNs))
    {
        return fail(ErrorCode::Graphics, "timed out waiting for the GPU");
    }
    slag::CommandBuffer* commandBuffer = frame.commandBuffer;

    // That frame has finished, so its timestamps are ready.
    if (frame.timestampsWritten && timestampFrequency > 0)
    {
        uint64_t ticks[2];
        std::memcpy(ticks, frame.timestamps->mappedData(), sizeof(ticks));
        gpuDrawTime = ticks[1] > ticks[0] ? (ticks[1] - ticks[0]) * 1'000'000'000ull / timestampFrequency : 0;
    }

    // The magnifier: its quads are built here, from this frame's settings.
    overlay.clear();
    if (magnifier)
    {
        if (Result<void> prepared = prepareOffscreen(); !prepared)
        {
            return std::unexpected(prepared.error());
        }
        const Magnifier& m = *magnifier;
        float width = static_cast<float>(m.sourceWidth * m.zoom);
        float height = static_cast<float>(m.sourceHeight * m.zoom);
        float x = static_cast<float>(m.x);
        float y = static_cast<float>(m.y);
        overlay.addRect(x - 2, y - 2, width + 4, height + 4, {0.9f, 0.6f, 0.1f, 1.0f}); // frame
        float frameWidth = static_cast<float>(swapchainSize.width);
        float frameHeight = static_cast<float>(swapchainSize.height);
        overlay.addTextured(x, y, width, height, static_cast<uint16_t>(offscreenSlot()), m.sourceX / frameWidth,
                            m.sourceY / frameHeight, (m.sourceX + m.sourceWidth) / frameWidth,
                            (m.sourceY + m.sourceHeight) / frameHeight, QuadKind::Image, {1, 1, 1, 1});
    }

    // --- 3. Copy the draw list where the GPU can read it ---
    if (Result<void> uploaded = upload(index, drawList, overlay); !uploaded)
    {
        return std::unexpected(uploaded.error());
    }

    // --- 4. Record: target layout, clear, draw the quads, present layout ---
    if (!commandBuffer->reset() || !commandBuffer->begin())
    {
        return fail(ErrorCode::Graphics, "couldn't start recording");
    }
    if (Result<void> uploaded = renderer.recordTextureUploads(commandBuffer, frame.staging, frame.stagingCapacity);
        !uploaded)
    {
        return std::unexpected(uploaded.error());
    }
    slag::Texture* target = swapchain->texture(image);
    // With a magnifier, the frame is drawn offscreen first. Either way the
    // old contents are discarded (Undefined), which is fine because every
    // frame redraws the whole window (spec §10.3). The offscreen texture
    // may still be read by the previous frame's overlay: that must finish.
    bool magnify = !overlay.quads().empty();
    slag::Texture* sceneTarget = magnify ? offscreen : target;
    slag::TextureBarrier toRenderTarget = {
        .syncBefore = magnify ? slag::BarrierSync::PixelShading : slag::BarrierSync::None,
        .syncAfter = slag::BarrierSync::RenderTarget,
        .accessAfter = slag::BarrierAccess::RenderTarget,
        .layoutBefore = slag::TextureLayout::Undefined,
        .layoutAfter = slag::TextureLayout::RenderTarget,
        .texture = sceneTarget,
    };
    commandBuffer->barrier({}, {}, {&toRenderTarget, 1});

    // sRGB blending renders through the plain view: values are written as
    // they are. Linear blending renders through the sRGB view, which treats
    // everything written to it, the clear color included, as linear light
    // and encodes it on write. So the authored clear color is converted to
    // linear first, and comes out on screen unchanged.
    bool linear = renderer.blendSpace == BlendSpace::Linear;
    auto toLinear = [](float c) {
        return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
    };
    Color clear = clearColor;
    if (linear)
    {
        clear = {toLinear(clearColor.r), toLinear(clearColor.g), toLinear(clearColor.b), clearColor.a};
    }
    slag::AttachmentView* swapchainView =
        linear ? swapchain->srgbAttachmentView(image) : swapchain->attachmentView(image);
    slag::ColorAttachment attachment = {
        .view = magnify ? (linear ? offscreenSrgbView : offscreenView) : swapchainView,
        .loadOp = slag::LoadOp::Clear,
        .storeOp = slag::StoreOp::Store,
        .clearValue = {.color = {clear.r, clear.g, clear.b, 1}}, // the window is only see-through where it's cut
    };
    QuadPushConstants push = {
        .quads = quadSlot(index),
        .clips = clipSlot(index),
        .viewportWidth = static_cast<float>(size.width),
        .viewportHeight = static_cast<float>(size.height),
        .linearOutput = linear ? 1u : 0u,
        .linearSampler = linearSamplerSlot,
        .pointSampler = pointSamplerSlot,
        .distanceFieldRange = renderer.distanceFieldRange,
        .firstQuad = 0,
    };
    commandBuffer->writeTimestamp(timestampPool, index * 2);
    commandBuffer->beginRendering({.colorAttachments = {&attachment, 1}});
    if (!drawList.quads().empty())
    {
        commandBuffer->bindPipeline(linear ? renderer.linearPipeline : renderer.srgbPipeline);
        commandBuffer->pushConstants(&push, sizeof(push));
        // Six vertices (two triangles) per quad, one instance per quad.
        auto count = static_cast<uint32_t>(drawList.quads().size());
        uint32_t cuts = drawList.cutCount();
        commandBuffer->draw(6, count - cuts);
        if (cuts > 0)
        {
            commandBuffer->bindPipeline(linear ? renderer.linearCutPipeline : renderer.srgbCutPipeline);
            push.firstQuad = count - cuts;
            commandBuffer->pushConstants(&push, sizeof(push));
            commandBuffer->draw(6, cuts);
        }
    }
    commandBuffer->endRendering();
    commandBuffer->writeTimestamp(timestampPool, index * 2 + 1);
    commandBuffer->resolveQueries(timestampPool, index * 2, 2, frame.timestamps, 0);
    frame.timestampsWritten = true;

    if (magnify)
    {
        // Copy the finished frame to the swapchain image, then draw the
        // overlay on top, reading the offscreen copy.
        slag::TextureBarrier toCopy[] = {
            {.syncBefore = slag::BarrierSync::RenderTarget,
             .syncAfter = slag::BarrierSync::Copy,
             .accessBefore = slag::BarrierAccess::RenderTarget,
             .accessAfter = slag::BarrierAccess::CopySource,
             .layoutBefore = slag::TextureLayout::RenderTarget,
             .layoutAfter = slag::TextureLayout::CopySource,
             .texture = offscreen},
            {.syncBefore = slag::BarrierSync::None,
             .syncAfter = slag::BarrierSync::Copy,
             .accessBefore = slag::BarrierAccess::NoAccess,
             .accessAfter = slag::BarrierAccess::CopyDest,
             .layoutBefore = slag::TextureLayout::Undefined,
             .layoutAfter = slag::TextureLayout::CopyDest,
             .texture = target},
        };
        commandBuffer->barrier({}, {}, toCopy);
        commandBuffer->copyTexture({.texture = target}, {.texture = offscreen}, swapchainSize.width,
                                   swapchainSize.height);
        slag::TextureBarrier toOverlay[] = {
            {.syncBefore = slag::BarrierSync::Copy,
             .syncAfter = slag::BarrierSync::PixelShading,
             .accessBefore = slag::BarrierAccess::CopySource,
             .accessAfter = slag::BarrierAccess::ShaderRead,
             .layoutBefore = slag::TextureLayout::CopySource,
             .layoutAfter = slag::TextureLayout::ShaderRead,
             .texture = offscreen},
            {.syncBefore = slag::BarrierSync::Copy,
             .syncAfter = slag::BarrierSync::RenderTarget,
             .accessBefore = slag::BarrierAccess::CopyDest,
             .accessAfter = slag::BarrierAccess::RenderTarget,
             .layoutBefore = slag::TextureLayout::CopyDest,
             .layoutAfter = slag::TextureLayout::RenderTarget,
             .texture = target},
        };
        commandBuffer->barrier({}, {}, toOverlay);
        slag::ColorAttachment overlayAttachment = {
            .view = swapchainView,
            .loadOp = slag::LoadOp::Load,
            .storeOp = slag::StoreOp::Store,
        };
        commandBuffer->beginRendering({.colorAttachments = {&overlayAttachment, 1}});
        commandBuffer->bindPipeline(linear ? renderer.linearPipeline : renderer.srgbPipeline);
        push.firstQuad = static_cast<uint32_t>(drawList.quads().size());
        commandBuffer->pushConstants(&push, sizeof(push));
        commandBuffer->draw(6, static_cast<uint32_t>(overlay.quads().size()));
        commandBuffer->endRendering();
    }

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

    // --- 5. Submit, signalling this frame's number when the GPU is done ---
    frame.lastUse = ++renderer.frameNumber;
    nextFrame = (nextFrame + 1) % framesInFlight;
    slag::SemaphoreValue done = {renderer.frameSemaphore, frame.lastUse};
    slag::CommandBuffer* submitted[] = {commandBuffer};
    slag::Swapchain* acquiredSwapchains[] = {swapchain};
    if (!renderer.queue->submit(
            {.commandBuffers = submitted, .signals = {&done, 1}, .acquiredSwapchains = acquiredSwapchains}))
    {
        return fail(ErrorCode::Graphics, "submit failed");
    }

    // --- 6. Present ---
    slag::Result<void> presented = renderer.queue->present(swapchain, slag::PresentMode::Fifo);
    readyForFrame = false;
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
