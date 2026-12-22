#include "render/Renderer.h"

#include "core/Log.h"
#include "render/EmbeddedShader.h"

#include <slag/Slag.h>

#if defined(_WIN32)
#include <slag/native/D3D12.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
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

// waitForFrame: how long to wait at a time, as nothing else happens
// meanwhile, and after how long to draw even so.
constexpr std::chrono::milliseconds frameWait{50};
constexpr std::chrono::seconds frameWaitLimit{1};

// Fixed resource heap slots for each frame's buffers. Slot 0 is left unused,
// so that 0 can mean "no texture" in a Quad.
constexpr uint32_t quadSlot(uint32_t frame)
{
    return 1 + frame * 2;
}
constexpr uint32_t clipSlot(uint32_t frame)
{
    return 2 + frame * 2;
}
// Textures take the slots from here up (a Quad's texture field is 16 bits).
constexpr uint32_t firstTextureSlot = 16;
// The magnifier's offscreen texture, read by the overlay's Image quad.
constexpr uint32_t offscreenSlot = 15;
constexpr uint32_t lastTextureSlot = 0xFFFF;

// Sampler heap slots.
constexpr uint32_t linearSamplerSlot = 0; // blends neighboring texels: distance fields
constexpr uint32_t pointSamplerSlot = 1;  // nearest texel: coverage drawn one texel per pixel

uint64_t alignUp(uint64_t value, uint64_t alignment)
{
    return (value + alignment - 1) / alignment * alignment;
}

// The swapchain's format, and the sRGB variant of it that Linear blending
// renders through (Slag gives 8-bit swapchains an sRGB view as well).
constexpr slag::PixelFormat swapchainFormat = slag::PixelFormat::B8G8R8A8Unorm;
constexpr slag::PixelFormat swapchainSrgbFormat = slag::PixelFormat::B8G8R8A8UnormSrgb;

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

// The binaries of one embedded shader, in the form Slag's pipeline creation
// takes: Slag uses the first one the backend accepts.
struct ShaderBinaries
{
    slag::ShaderBinary binaries[2];
    uint32_t count = 0;

    explicit ShaderBinaries(const EmbeddedShader& shader)
    {
        if (!shader.spirv.empty())
        {
            binaries[count++] = {slag::ShaderFormat::Spirv, shader.spirv.data(), shader.spirv.size()};
        }
        if (!shader.dxil.empty())
        {
            binaries[count++] = {slag::ShaderFormat::Dxil, shader.dxil.data(), shader.dxil.size()};
        }
    }

    slag::ShaderStage stage(const char* entryPoint) const
    {
        return {.binaries = {binaries, count}, .entryPoint = entryPoint};
    }
};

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

    // Samplers never change, so they're written once. Clamp: a texture's
    // edge texels repeat outward rather than wrapping to the far side.
    slag::SamplerDescriptor linear = {.minFilter = slag::Filter::Linear, .magFilter = slag::Filter::Linear,
                                      .mipFilter = slag::Filter::Point, .addressU = slag::AddressMode::Clamp,
                                      .addressV = slag::AddressMode::Clamp, .addressW = slag::AddressMode::Clamp};
    slag::SamplerDescriptor point = linear;
    point.minFilter = slag::Filter::Point;
    point.magFilter = slag::Filter::Point;
    renderer->device->writeSampler(linearSamplerSlot, linear);
    renderer->device->writeSampler(pointSamplerSlot, point);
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

    // GPU timing: each frame writes a timestamp before and after its draw,
    // and copies them into a small CPU-readable buffer of its own.
    slag::Result<slag::QueryPool*> pool = renderer->device->createQueryPool(
        {.type = slag::QueryType::Timestamp, .count = 2 * framesInFlight, .debugName = "frame timestamps"});
    if (!pool)
    {
        return fail(ErrorCode::Graphics, "couldn't create the timestamp pool");
    }
    renderer->timestampPool = pool.value();
    renderer->timestampFrequency = renderer->queue->timestampFrequency();
    for (FrameBuffers& buffers : renderer->frameBuffers)
    {
        slag::Result<slag::Buffer*> created = renderer->device->createBuffer({
            .size = 2 * sizeof(uint64_t),
            .placement = slag::Placement::automatic(slag::MemoryKind::Readback),
            .debugName = "frame timestamps",
        });
        if (!created)
        {
            return fail(ErrorCode::Graphics, "couldn't create the timestamp buffer");
        }
        buffers.timestamps = created.value();
    }

    if (Result<void> pipelines = renderer->createPipelines(); !pipelines)
    {
        return std::unexpected(pipelines.error());
    }

    // --- Swapchain ---
    // Two images and a frame latency of one keep input latency low: a frame
    // rendered now is on screen at the next refresh (spec §10.3).
    slag::Result<slag::Swapchain*> swapchain = renderer->device->createSwapchain({
        .window = toSlag(window),
        .queue = renderer->queue,
        .width = size.width,
        .height = size.height,
        .minImageCount = 2,
        .format = swapchainFormat,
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
#if defined(_WIN32)
        renderer->readySignal = slag::d3d12::native(renderer->swapchain)->GetFrameLatencyWaitableObject();
#endif
    }
    return renderer;
}

Result<void> Renderer::createPipelines()
{
    ShaderBinaries vertex(quadVertexShader);
    ShaderBinaries pixel(quadPixelShader);

    // Premultiplied-alpha blending: the shader has already multiplied color
    // by alpha, so the result is  source + destination * (1 - source alpha).
    slag::BlendState blend;
    blend.targets[0] = {
        .blendEnable = true,
        .srcColorFactor = slag::BlendFactor::One,
        .destColorFactor = slag::BlendFactor::InvSrcAlpha,
        .srcAlphaFactor = slag::BlendFactor::One,
        .destAlphaFactor = slag::BlendFactor::InvSrcAlpha,
    };

    // The two pipelines differ only in the target format they render to.
    const slag::PixelFormat srgbSpaceFormats[] = {swapchainFormat};
    const slag::PixelFormat linearSpaceFormats[] = {swapchainSrgbFormat};
    slag::Result<slag::Pipeline*> srgb = device->createGraphicsPipeline({
        .vertex = vertex.stage("vertexMain"),
        .pixel = pixel.stage("pixelMain"),
        .blend = blend,
        .colorFormats = srgbSpaceFormats,
        .debugName = "quads (sRGB blending)",
    });
    if (!srgb)
    {
        return fail(ErrorCode::Graphics, "couldn't create the quad pipeline");
    }
    srgbPipeline = srgb.value();
    slag::Result<slag::Pipeline*> linear = device->createGraphicsPipeline({
        .vertex = vertex.stage("vertexMain"),
        .pixel = pixel.stage("pixelMain"),
        .blend = blend,
        .colorFormats = linearSpaceFormats,
        .debugName = "quads (linear blending)",
    });
    if (!linear)
    {
        return fail(ErrorCode::Graphics, "couldn't create the quad pipeline");
    }
    linearPipeline = linear.value();
    return {};
}

Renderer::~Renderer()
{
    // If create() failed partway, some members are still null; only destroy
    // what was actually created.
    if (device)
    {
        // Nothing may be destroyed while the GPU might still be using it.
        (void)queue->waitIdle();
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
        for (FrameBuffers& buffers : frameBuffers)
        {
            for (slag::Buffer* buffer : {buffers.quads, buffers.clips, buffers.staging, buffers.timestamps})
            {
                if (buffer)
                {
                    device->destroy(buffer);
                }
            }
        }
        for (TextureEntry& entry : textures)
        {
            device->destroy(entry.texture);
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
        if (srgbPipeline)
        {
            device->destroy(srgbPipeline);
        }
        if (linearPipeline)
        {
            device->destroy(linearPipeline);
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

Result<void> Renderer::upload(uint32_t index, const DrawList& drawList, const DrawList& overlayList)
{
    FrameBuffers& buffers = frameBuffers[index];
    std::span<const Quad> quads = drawList.quads();
    std::span<const ClipRect> clips = drawList.clips();
    std::span<const Quad> overlayQuads = overlayList.quads(); // unclipped

    // Grow a buffer that's too small: double it (or more), so a draw list
    // that grows a little each frame doesn't reallocate every frame. It is
    // safe to destroy the old buffer right away: drawFrame has already
    // waited for the last frame that used this index.
    auto ensureCapacity = [&](slag::Buffer*& buffer, uint32_t& capacity, size_t needed, uint32_t stride,
                              uint32_t slot, const char* name) -> Result<void> {
        if (needed <= capacity)
        {
            return {};
        }
        uint32_t newCapacity = std::max({static_cast<uint32_t>(needed), capacity * 2, 256u});
        if (buffer)
        {
            device->destroy(buffer);
            buffer = nullptr;
            capacity = 0;
        }
        slag::Result<slag::Buffer*> created = device->createBuffer({
            .size = uint64_t{newCapacity} * stride,
            .placement = slag::Placement::automatic(slag::MemoryKind::Upload),
            .debugName = name,
        });
        if (!created)
        {
            return fail(ErrorCode::Graphics, std::format("couldn't allocate {} bytes for {}", newCapacity * stride, name));
        }
        buffer = created.value();
        capacity = newCapacity;
        // Point this frame's heap slot at the new buffer. Only this frame
        // index uses the slot, and its last use is finished.
        device->writeStructuredBuffer(slot, {.buffer = buffer, .count = capacity, .stride = stride});
        return {};
    };

    if (Result<void> grown = ensureCapacity(buffers.quads, buffers.quadCapacity, quads.size() + overlayQuads.size(),
                                            sizeof(Quad),
                                            quadSlot(index), "quads");
        !grown)
    {
        return grown;
    }
    if (Result<void> grown = ensureCapacity(buffers.clips, buffers.clipCapacity, clips.size(), sizeof(ClipRect),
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
        std::memcpy(buffers.quads->mappedData(), quads.data(), quads.size_bytes());
    }
    if (!overlayQuads.empty())
    {
        std::memcpy(static_cast<uint8_t*>(buffers.quads->mappedData()) + quads.size_bytes(), overlayQuads.data(),
                    overlayQuads.size_bytes());
    }
    if (!clips.empty())
    {
        std::memcpy(buffers.clips->mappedData(), clips.data(), clips.size_bytes());
    }
    return {};
}

Result<void> Renderer::prepareOffscreen()
{
    if (offscreen && offscreenSize.width == swapchainSize.width && offscreenSize.height == swapchainSize.height)
    {
        return {};
    }
    // The old one may still be in use by frames in flight.
    if (offscreen)
    {
        (void)queue->waitIdle();
        device->destroy(offscreenView);
        device->destroy(offscreenSrgbView);
        device->destroy(offscreen);
        offscreen = nullptr;
        offscreenView = offscreenSrgbView = nullptr;
    }
    // The swapchain's format, so it can be copied to the swapchain image;
    // and an sRGB view, so Linear blending renders into it as it does into
    // the swapchain.
    const slag::PixelFormat castable[] = {swapchainSrgbFormat};
    slag::Result<slag::Texture*> texture = device->createTexture2D({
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
    slag::Result<slag::AttachmentView*> view = device->createAttachmentView({.texture = offscreen});
    slag::Result<slag::AttachmentView*> srgbView =
        device->createAttachmentView({.texture = offscreen, .format = swapchainSrgbFormat});
    if (!view || !srgbView)
    {
        return fail(ErrorCode::Graphics, "couldn't create the offscreen frame's views");
    }
    offscreenView = view.value();
    offscreenSrgbView = srgbView.value();
    device->writeTexture(offscreenSlot, {.texture = offscreen});
    offscreenSize = swapchainSize;
    return {};
}

Result<TextureSlot> Renderer::createTexture(TextureFormat format, uint32_t width, uint32_t height)
{
    uint32_t slot = firstTextureSlot + static_cast<uint32_t>(textures.size());
    if (slot > lastTextureSlot)
    {
        return fail(ErrorCode::Graphics, "out of texture slots");
    }
    slag::Result<slag::Texture*> created = device->createTexture2D({
        .format = format == TextureFormat::R8 ? slag::PixelFormat::R8Unorm : slag::PixelFormat::R8G8B8A8Unorm,
        .width = width,
        .height = height,
        .placement = slag::Placement::automatic(slag::MemoryKind::GpuOnly),
        .debugName = "texture",
    });
    if (!created)
    {
        return fail(ErrorCode::Graphics, std::format("couldn't create a {}x{} texture", width, height));
    }
    TextureEntry entry = {created.value(), format == TextureFormat::R8 ? 1u : 4u, width, height, false};
    textures.push_back(entry);
    // The descriptor can be written now: shaders only read the texture once
    // the first upload has put it in the ShaderRead layout. Texels never
    // uploaded stay undefined (no zero fill: that would mean staging the
    // whole texture's worth of zeros, megabytes for an atlas page).
    device->writeTexture(slot, {.texture = entry.texture});

    return static_cast<TextureSlot>(slot);
}

Result<void> Renderer::updateTexture(TextureSlot texture, uint32_t x, uint32_t y, uint32_t width, uint32_t height,
                                     std::span<const uint8_t> source, size_t rowBytes)
{
    if (texture < firstTextureSlot || texture - firstTextureSlot >= textures.size())
    {
        return fail(ErrorCode::Graphics, std::format("no texture in slot {}", texture));
    }
    const TextureEntry& entry = textures[texture - firstTextureSlot];
    if (width == 0 || height == 0)
    {
        return {};
    }
    size_t texelBytes = size_t{width} * entry.bytesPerTexel;
    if (x + width > entry.width || y + height > entry.height || rowBytes < texelBytes ||
        source.size() < (height - 1) * rowBytes + texelBytes)
    {
        return fail(ErrorCode::Graphics, "texture update out of bounds");
    }
    // Slag's copies read rows a multiple of 256 bytes apart, starting at a
    // multiple of 512: lay the texels out that way now, so the frame only
    // has to copy one block into its staging buffer.
    uint32_t rowPitch = static_cast<uint32_t>(alignUp(texelBytes, slag::alignment::textureCopyRowPitch));
    uint64_t offset = alignUp(pendingTexels.size(), slag::alignment::textureCopyOffset);
    pendingTexels.resize(offset + uint64_t{rowPitch} * height);
    for (uint32_t row = 0; row < height; ++row)
    {
        std::memcpy(&pendingTexels[offset + uint64_t{row} * rowPitch], &source[row * rowBytes], texelBytes);
    }
    pendingUploads.push_back({texture, x, y, width, height, offset, rowPitch});
    return {};
}

Result<void> Renderer::recordTextureUploads(uint32_t index, slag::CommandBuffer* commandBuffer)
{
    if (pendingUploads.empty())
    {
        return {};
    }
    FrameBuffers& buffers = frameBuffers[index];
    if (pendingTexels.size() > buffers.stagingCapacity)
    {
        // As with the draw list's buffers: this frame index's last use is
        // finished, so the old buffer can go right away.
        uint64_t capacity = std::max<uint64_t>({pendingTexels.size(), buffers.stagingCapacity * 2, 65536});
        if (buffers.staging)
        {
            device->destroy(buffers.staging);
            buffers.staging = nullptr;
            buffers.stagingCapacity = 0;
        }
        slag::Result<slag::Buffer*> created = device->createBuffer({
            .size = capacity,
            .placement = slag::Placement::automatic(slag::MemoryKind::Upload),
            .debugName = "texture staging",
        });
        if (!created)
        {
            return fail(ErrorCode::Graphics, std::format("couldn't allocate {} bytes for texture uploads", capacity));
        }
        buffers.staging = created.value();
        buffers.stagingCapacity = capacity;
    }
    std::memcpy(buffers.staging->mappedData(), pendingTexels.data(), pendingTexels.size());

    // Every texture being written: into the CopyDest layout, copy, then
    // back to ShaderRead for the draw. A texture written for the first time
    // starts Undefined (nothing to keep); otherwise earlier frames' pixel
    // shaders must be done reading it before the copy overwrites it.
    std::vector<slag::TextureBarrier> toCopy;
    std::vector<slag::TextureBarrier> toRead;
    std::vector<bool> listed(textures.size(), false);
    for (const PendingUpload& upload : pendingUploads)
    {
        size_t i = upload.texture - firstTextureSlot;
        if (listed[i])
        {
            continue;
        }
        listed[i] = true;
        TextureEntry& entry = textures[i];
        toCopy.push_back({
            .syncBefore = entry.readable ? slag::BarrierSync::PixelShading : slag::BarrierSync::None,
            .syncAfter = slag::BarrierSync::Copy,
            .accessBefore = entry.readable ? slag::BarrierAccess::ShaderRead : slag::BarrierAccess::NoAccess,
            .accessAfter = slag::BarrierAccess::CopyDest,
            .layoutBefore = entry.readable ? slag::TextureLayout::ShaderRead : slag::TextureLayout::Undefined,
            .layoutAfter = slag::TextureLayout::CopyDest,
            .texture = entry.texture,
        });
        toRead.push_back({
            .syncBefore = slag::BarrierSync::Copy,
            .syncAfter = slag::BarrierSync::PixelShading,
            .accessBefore = slag::BarrierAccess::CopyDest,
            .accessAfter = slag::BarrierAccess::ShaderRead,
            .layoutBefore = slag::TextureLayout::CopyDest,
            .layoutAfter = slag::TextureLayout::ShaderRead,
            .texture = entry.texture,
        });
        entry.readable = true;
    }
    commandBuffer->barrier({}, {}, toCopy);
    for (const PendingUpload& upload : pendingUploads)
    {
        commandBuffer->copyBufferToTexture(
            {.texture = textures[upload.texture - firstTextureSlot].texture, .x = upload.x, .y = upload.y},
            {.buffer = buffers.staging, .offset = upload.offset, .rowPitch = upload.rowPitch}, upload.width,
            upload.height);
    }
    commandBuffer->barrier({}, {}, toRead);
    pendingUploads.clear();
    pendingTexels.clear();
    return {};
}

bool Renderer::waitForFrame()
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
    readyForFrame = WaitForSingleObject(readySignal, static_cast<DWORD>(frameWait.count())) == WAIT_OBJECT_0;
#else
    // Any error but a timeout isn't about waiting; drawFrame will report it.
    readyForFrame =
        swapchain->waitForNextFrame(std::chrono::nanoseconds(frameWait).count()).status() != slag::Status::Timeout;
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

Result<FrameOutcome> Renderer::drawFrame(platform::PixelSize size, Color clearColor, const DrawList& drawList)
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

    // --- 2. Wait until this frame index's command buffer and upload buffers are free ---
    // They were last used framesInFlight frames ago; that frame's submit
    // signals frameSemaphore with its frame number.
    if (frameNumber >= framesInFlight)
    {
        if (!frameSemaphore->wait(frameNumber - framesInFlight + 1, gpuTimeoutNs))
        {
            return fail(ErrorCode::Graphics, "timed out waiting for the GPU");
        }
    }
    uint32_t index = static_cast<uint32_t>(frameNumber % framesInFlight);
    slag::CommandBuffer* commandBuffer = commandBuffers[index];

    // That frame has finished, so its timestamps are ready.
    if (frameBuffers[index].timestampsWritten && timestampFrequency > 0)
    {
        uint64_t ticks[2];
        std::memcpy(ticks, frameBuffers[index].timestamps->mappedData(), sizeof(ticks));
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
        overlay.addTextured(x, y, width, height, static_cast<uint16_t>(offscreenSlot), m.sourceX / frameWidth,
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
    if (Result<void> uploaded = recordTextureUploads(index, commandBuffer); !uploaded)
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
    bool linear = blendSpace == BlendSpace::Linear;
    auto toLinear = [](float c) {
        return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
    };
    Color clear = clearColor;
    if (linear)
    {
        clear = {toLinear(clearColor.r), toLinear(clearColor.g), toLinear(clearColor.b), clearColor.a};
    }
    slag::AttachmentView* swapchainView = linear ? swapchain->srgbAttachmentView(image) : swapchain->attachmentView(image);
    slag::ColorAttachment attachment = {
        .view = magnify ? (linear ? offscreenSrgbView : offscreenView) : swapchainView,
        .loadOp = slag::LoadOp::Clear,
        .storeOp = slag::StoreOp::Store,
        .clearValue = {.color = {clear.r, clear.g, clear.b, clear.a}},
    };
    QuadPushConstants push = {
        .quads = quadSlot(index),
        .clips = clipSlot(index),
        .viewportWidth = static_cast<float>(size.width),
        .viewportHeight = static_cast<float>(size.height),
        .linearOutput = linear ? 1u : 0u,
        .linearSampler = linearSamplerSlot,
        .pointSampler = pointSamplerSlot,
        .distanceFieldRange = distanceFieldRange,
        .firstQuad = 0,
    };
    commandBuffer->writeTimestamp(timestampPool, index * 2);
    commandBuffer->beginRendering({.colorAttachments = {&attachment, 1}});
    if (!drawList.quads().empty())
    {
        commandBuffer->bindPipeline(linear ? linearPipeline : srgbPipeline);
        commandBuffer->pushConstants(&push, sizeof(push));
        // Six vertices (two triangles) per quad, one instance per quad.
        commandBuffer->draw(6, static_cast<uint32_t>(drawList.quads().size()));
    }
    commandBuffer->endRendering();
    commandBuffer->writeTimestamp(timestampPool, index * 2 + 1);
    commandBuffer->resolveQueries(timestampPool, index * 2, 2, frameBuffers[index].timestamps, 0);
    frameBuffers[index].timestampsWritten = true;

    if (magnify)
    {
        // Copy the finished frame to the swapchain image, then draw the
        // overlay on top, reading the offscreen copy.
        slag::TextureBarrier toCopy[] = {
            {.syncBefore = slag::BarrierSync::RenderTarget, .syncAfter = slag::BarrierSync::Copy,
             .accessBefore = slag::BarrierAccess::RenderTarget, .accessAfter = slag::BarrierAccess::CopySource,
             .layoutBefore = slag::TextureLayout::RenderTarget, .layoutAfter = slag::TextureLayout::CopySource,
             .texture = offscreen},
            {.syncBefore = slag::BarrierSync::None, .syncAfter = slag::BarrierSync::Copy,
             .accessBefore = slag::BarrierAccess::NoAccess, .accessAfter = slag::BarrierAccess::CopyDest,
             .layoutBefore = slag::TextureLayout::Undefined, .layoutAfter = slag::TextureLayout::CopyDest,
             .texture = target},
        };
        commandBuffer->barrier({}, {}, toCopy);
        commandBuffer->copyTexture({.texture = target}, {.texture = offscreen}, swapchainSize.width,
                                   swapchainSize.height);
        slag::TextureBarrier toOverlay[] = {
            {.syncBefore = slag::BarrierSync::Copy, .syncAfter = slag::BarrierSync::PixelShading,
             .accessBefore = slag::BarrierAccess::CopySource, .accessAfter = slag::BarrierAccess::ShaderRead,
             .layoutBefore = slag::TextureLayout::CopySource, .layoutAfter = slag::TextureLayout::ShaderRead,
             .texture = offscreen},
            {.syncBefore = slag::BarrierSync::Copy, .syncAfter = slag::BarrierSync::RenderTarget,
             .accessBefore = slag::BarrierAccess::CopyDest, .accessAfter = slag::BarrierAccess::RenderTarget,
             .layoutBefore = slag::TextureLayout::CopyDest, .layoutAfter = slag::TextureLayout::RenderTarget,
             .texture = target},
        };
        commandBuffer->barrier({}, {}, toOverlay);
        slag::ColorAttachment overlayAttachment = {
            .view = swapchainView,
            .loadOp = slag::LoadOp::Load,
            .storeOp = slag::StoreOp::Store,
        };
        commandBuffer->beginRendering({.colorAttachments = {&overlayAttachment, 1}});
        commandBuffer->bindPipeline(linear ? linearPipeline : srgbPipeline);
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
    ++frameNumber;
    slag::SemaphoreValue done = {frameSemaphore, frameNumber};
    slag::CommandBuffer* submitted[] = {commandBuffer};
    slag::Swapchain* acquiredSwapchains[] = {swapchain};
    if (!queue->submit({.commandBuffers = submitted, .signals = {&done, 1}, .acquiredSwapchains = acquiredSwapchains}))
    {
        return fail(ErrorCode::Graphics, "submit failed");
    }

    // --- 6. Present ---
    slag::Result<void> presented = queue->present(swapchain, slag::PresentMode::Fifo);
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
