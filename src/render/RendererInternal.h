#pragma once

// What Renderer.cpp and WindowRenderer.cpp both need to know: formats, and
// what's where in the GPU's heaps. Not for other files.

#include <slag/Slag.h>

#include <cstdint>

namespace osmium::render {

// How long to wait for the GPU before giving up on a frame (one second).
constexpr uint64_t gpuTimeoutNs = 1'000'000'000;

// The GPU finds buffers and textures by their number (slot) in one heap.
// Slot 0 is left unused, so that 0 can mean "no texture" in a Quad. Then
// each window has a few slots for its own buffers, and textures take the
// rest (a Quad's texture field is 16 bits).
constexpr uint32_t maxWindows = 100;
constexpr uint32_t firstWindowSlot = 1;
constexpr uint32_t slotsPerWindow = 5; // quads and clips for two frames, and the magnifier's texture
constexpr uint32_t firstTextureSlot = firstWindowSlot + maxWindows * slotsPerWindow;
constexpr uint32_t lastTextureSlot = 0xFFFF;

// Sampler heap slots.
constexpr uint32_t linearSamplerSlot = 0; // blends neighboring texels: distance fields
constexpr uint32_t pointSamplerSlot = 1;  // nearest texel: coverage drawn one texel per pixel

// The swapchain's format, and the sRGB variant of it that Linear blending
// renders through (Slag gives 8-bit swapchains an sRGB view as well).
constexpr slag::PixelFormat swapchainFormat = slag::PixelFormat::B8G8R8A8Unorm;
constexpr slag::PixelFormat swapchainSrgbFormat = slag::PixelFormat::B8G8R8A8UnormSrgb;

} // namespace osmium::render
