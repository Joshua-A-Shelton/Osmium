#include "render/Renderer.h"

#include "core/Log.h"
#include "render/EmbeddedShader.h"
#include "render/RendererInternal.h"

#include <slag/Slag.h>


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

uint64_t alignUp(uint64_t value, uint64_t alignment)
{
    return (value + alignment - 1) / alignment * alignment;
}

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

Result<std::unique_ptr<Renderer>> Renderer::create()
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

    slag::Result<slag::Semaphore*> semaphore = renderer->device->createSemaphore({.debugName = "frames"});
    if (!semaphore)
    {
        return fail(ErrorCode::Graphics, "couldn't create the frame semaphore");
    }
    renderer->frameSemaphore = semaphore.value();

    if (Result<void> pipelines = renderer->createPipelines(); !pipelines)
    {
        return std::unexpected(pipelines.error());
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

    // Taking away: what's there is multiplied by (1 - source alpha), its own
    // alpha too, and nothing is added.
    slag::BlendState cut = blend;
    cut.targets[0].srcColorFactor = slag::BlendFactor::Zero;
    cut.targets[0].srcAlphaFactor = slag::BlendFactor::Zero;

    // Otherwise the pipelines differ only in the target format they render to.
    struct Variant
    {
        slag::Pipeline*& pipeline;
        const slag::BlendState& blend;
        slag::PixelFormat format;
        const char* name;
    };
    for (const Variant& variant : {
             Variant{srgbPipeline, blend, swapchainFormat, "quads (sRGB blending)"},
             Variant{linearPipeline, blend, swapchainSrgbFormat, "quads (linear blending)"},
             Variant{srgbCutPipeline, cut, swapchainFormat, "cuts (sRGB)"},
             Variant{linearCutPipeline, cut, swapchainSrgbFormat, "cuts (linear)"},
         })
    {
        slag::Result<slag::Pipeline*> created = device->createGraphicsPipeline({
            .vertex = vertex.stage("vertexMain"),
            .pixel = pixel.stage("pixelMain"),
            .blend = variant.blend,
            .colorFormats = {&variant.format, 1},
            .debugName = variant.name,
        });
        if (!created)
        {
            return fail(ErrorCode::Graphics, "couldn't create the quad pipeline");
        }
        variant.pipeline = created.value();
    }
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
        for (TextureEntry& entry : textures)
        {
            device->destroy(entry.texture);
        }
        for (slag::Pipeline* pipeline : {srgbPipeline, linearPipeline, srgbCutPipeline, linearCutPipeline})
        {
            if (pipeline)
            {
                device->destroy(pipeline);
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

std::optional<uint32_t> Renderer::takeWindowIndex()
{
    auto unused = std::ranges::find(windowIndexes, false);
    uint32_t index = static_cast<uint32_t>(unused - windowIndexes.begin());
    if (index >= maxWindows)
    {
        return std::nullopt;
    }
    if (unused == windowIndexes.end())
    {
        windowIndexes.push_back(true);
    }
    else
    {
        *unused = true;
    }
    return index;
}

void Renderer::giveBackWindowIndex(uint32_t index)
{
    windowIndexes[index] = false;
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

Result<void> Renderer::recordTextureUploads(slag::CommandBuffer* commandBuffer, slag::Buffer*& staging,
                                            uint64_t& stagingCapacity)
{
    if (pendingUploads.empty())
    {
        return {};
    }
    if (pendingTexels.size() > stagingCapacity)
    {
        // The frame that last used it has finished, so it can go right away.
        uint64_t capacity = std::max<uint64_t>({pendingTexels.size(), stagingCapacity * 2, 65536});
        if (staging)
        {
            device->destroy(staging);
            staging = nullptr;
            stagingCapacity = 0;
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
        staging = created.value();
        stagingCapacity = capacity;
    }
    std::memcpy(staging->mappedData(), pendingTexels.data(), pendingTexels.size());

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
            {.buffer = staging, .offset = upload.offset, .rowPitch = upload.rowPitch}, upload.width,
            upload.height);
    }
    commandBuffer->barrier({}, {}, toRead);
    pendingUploads.clear();
    pendingTexels.clear();
    return {};
}

} // namespace osmium::render
