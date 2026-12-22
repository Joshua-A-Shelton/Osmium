// textlab: the text rendering comparison (spec §10.4). The same lines of
// code, drawn with our MSDF generator and our coverage rasterizer side by
// side, at 11, 13, 16 and 24 pixels (times the density, 1x or 2x).
//
// Keys (also printed at startup):
//   F       swap sides          L   sRGB / linear blending
//   D       1x / 2x density     M   magnifier on / off (follows the mouse)
//   - / =   magnifier zoom      T   measure: generation time, memory, GPU time
//   Esc     quit
// --measure: take the T measurements once at startup, then quit.
// Measurements go to the console, so no text on screen is drawn by one of
// the two methods being compared.

#include "core/Log.h"
#include "editor/AtlasTextures.h"
#include "platform/Platform.h"
#include "render/Renderer.h"
#include "render/WindowRenderer.h"
#include "text/Font.h"
#include "text/GlyphCache.h"

#include <slag/native/D3D12Agility.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

#if defined(OSMIUM_AGILITY_SDK_VERSION)
SLAG_D3D12_AGILITY_SDK_EXPORTS(OSMIUM_AGILITY_SDK_VERSION, ".\\D3D12\\")
#endif

namespace {

using namespace osmium;
using render::Color;

constexpr Color background = {0x1E / 255.0f, 0x1F / 255.0f, 0x26 / 255.0f, 1.0f};
constexpr Color textColor = {0xD8 / 255.0f, 0xDA / 255.0f, 0xE0 / 255.0f, 1.0f};
constexpr Color dividerColor = {0x6C / 255.0f, 0x70 / 255.0f, 0x86 / 255.0f, 1.0f};

constexpr float sizes[] = {11.0f, 13.0f, 16.0f, 24.0f};

// Code-like lines with the details that tell renderers apart: thin
// strokes, similar shapes (il1I|, 0Oo), punctuation, and dense operators.
constexpr std::u32string_view sample[] = {
    U"int main(int argc, char** argv) {",
    U"    return std::ranges::count_if(lines, [](auto& l) { return l.empty(); });",
    U"il1I| 0Oo {}[]() <=> -> => != == ;:., '\"` @#$%^&*~",
};

void printHelp()
{
    std::printf("textlab keys:\n"
                "  F      swap sides            L      sRGB / linear blending\n"
                "  D      1x / 2x density       M      magnifier (follows the mouse)\n"
                "  - / =  magnifier zoom        T      measure (generation, memory, GPU time)\n"
                "  Esc    quit\n");
}

enum class Method
{
    Msdf,
    Coverage,
};

// What a frame shows: both methods side by side (the comparison), or one
// method in both panes, or nothing (for timing).
enum class Scene
{
    Comparison,
    MsdfOnly,
    CoverageOnly,
    Empty,
};

// Everything needed to lay out text both ways.
struct TextLab
{
    const text::Font& font;
    text::CoverageGlyphCache coverage;
    text::MsdfGlyphCache msdf;
    editor::AtlasTextures coverageTextures;
    editor::AtlasTextures msdfTextures;
    // The first error from creating a texture, reported after layout.
    std::optional<Error> failure;

    TextLab(const text::Font& sourceFont, render::Renderer& renderer)
        : font(sourceFont), coverage(sourceFont), msdf(sourceFont),
          coverageTextures(renderer, render::TextureFormat::R8), msdfTextures(renderer, render::TextureFormat::Rgba8)
    {
    }

    render::TextureSlot slotFor(editor::AtlasTextures& textures, const text::GlyphAtlas& atlas, uint16_t page)
    {
        Result<render::TextureSlot> slot = textures.slot(atlas, page);
        if (!slot && !failure)
        {
            failure = slot.error();
        }
        return slot.value_or(0);
    }

    float advance(text::GlyphId id, float pixelSize) const
    {
        return font.glyphMetrics(id).advanceWidth * pixelSize / font.metrics().unitsPerEm;
    }

    // One line with coverage glyphs: each glyph's image is made for the
    // pen's fractional x (in quarter pixels), and drawn at a whole pixel.
    void drawCoverage(render::DrawList& list, std::u32string_view line, float x, float baseline, float pixelSize,
                      uint16_t clip)
    {
        float pageSize = static_cast<float>(coverage.atlas().pageSize());
        float pen = x;
        for (char32_t c : line)
        {
            text::GlyphId id = font.glyphFor(c);
            float whole = std::floor(pen);
            uint32_t step = static_cast<uint32_t>(std::lround((pen - whole) * text::subpixelSteps));
            if (step == text::subpixelSteps)
            {
                whole += 1.0f;
                step = 0;
            }
            text::AtlasGlyph glyph = coverage.glyph(id, pixelSize, step);
            if (glyph.width > 0)
            {
                list.addTextured(whole + glyph.left, baseline - glyph.top, glyph.width, glyph.height,
                                 slotFor(coverageTextures, coverage.atlas(), glyph.page), glyph.x / pageSize, glyph.y / pageSize,
                                 (glyph.x + glyph.width) / pageSize, (glyph.y + glyph.height) / pageSize,
                                 render::QuadKind::CoverageGlyph, textColor, clip);
            }
            pen += advance(id, pixelSize);
        }
    }

    // One line with distance-field glyphs: one image per glyph, scaled to
    // the size, placed at the pen's exact position.
    void drawMsdf(render::DrawList& list, std::u32string_view line, float x, float baseline, float pixelSize,
                  uint16_t clip)
    {
        float pageSize = static_cast<float>(msdf.atlas().pageSize());
        float scale = pixelSize / msdf.texelsPerEm(); // pixels per field texel
        float pen = x;
        for (char32_t c : line)
        {
            text::GlyphId id = font.glyphFor(c);
            text::AtlasGlyph glyph = msdf.glyph(id);
            if (glyph.width > 0)
            {
                list.addTextured(pen + glyph.left * scale, baseline - glyph.top * scale, glyph.width * scale,
                                 glyph.height * scale, slotFor(msdfTextures, msdf.atlas(), glyph.page),
                                 glyph.x / pageSize,
                                 glyph.y / pageSize, (glyph.x + glyph.width) / pageSize,
                                 (glyph.y + glyph.height) / pageSize, render::QuadKind::DistanceField, textColor, clip);
            }
            pen += advance(id, pixelSize);
        }
    }

    void drawLine(Method method, render::DrawList& list, std::u32string_view line, float x, float baseline,
                  float pixelSize, uint16_t clip)
    {
        if (method == Method::Msdf)
        {
            drawMsdf(list, line, x, baseline, pixelSize, clip);
        }
        else
        {
            drawCoverage(list, line, x, baseline, pixelSize, clip);
        }
    }
};

struct Settings
{
    bool flipped = false; // false: MSDF left, coverage right
    float density = 1.0f; // 2: every size doubled, as on a 2x display
    bool magnifier = false;
    uint32_t zoom = 8;
};

void printSettings(const Settings& settings, render::BlendSpace blend)
{
    std::printf("[%s left | %s right]  %s blending, %gx density, magnifier %s (zoom %u)\n",
                settings.flipped ? "coverage" : "MSDF", settings.flipped ? "MSDF" : "coverage",
                blend == render::BlendSpace::Linear ? "linear" : "sRGB", settings.density,
                settings.magnifier ? "on" : "off", settings.zoom);
    std::fflush(stdout);
}

// Lays out a scene: the sample lines at every size, one pane per half.
void layoutScene(TextLab& lab, render::DrawList& list, Scene scene, const Settings& settings, platform::PixelSize size)
{
    list.clear();
    if (scene == Scene::Empty)
    {
        return;
    }
    float width = static_cast<float>(size.width);
    float height = static_cast<float>(size.height);
    float half = width / 2.0f;
    list.addRect(half - 1.0f, 0, 2, height, dividerColor);
    // Each pane's text stops at the divider.
    uint16_t leftPane = list.addClip(0, 0, half - 1.0f, height);
    uint16_t rightPane = list.addClip(half + 1.0f, 0, half - 1.0f, height);
    Method left = settings.flipped ? Method::Coverage : Method::Msdf;
    Method right = settings.flipped ? Method::Msdf : Method::Coverage;
    if (scene == Scene::MsdfOnly)
    {
        left = right = Method::Msdf;
    }
    else if (scene == Scene::CoverageOnly)
    {
        left = right = Method::Coverage;
    }
    float margin = 16.0f * settings.density;
    float y = 20.0f * settings.density;
    for (float base : sizes)
    {
        float pixelSize = base * settings.density;
        for (std::u32string_view line : sample)
        {
            y += std::ceil(pixelSize * 1.5f);
            lab.drawLine(left, list, line, margin, y, pixelSize, leftPane);
            lab.drawLine(right, list, line, half + margin, y, pixelSize, rightPane);
        }
        y += pixelSize;
    }
}

double megabytes(uint64_t bytes)
{
    return static_cast<double>(bytes) / (1024.0 * 1024.0);
}

void printAtlas(const char* name, const text::GlyphAtlas& atlas)
{
    uint64_t pageBytes = uint64_t{atlas.pageSize()} * atlas.pageSize() * atlas.bytesPerTexel();
    std::printf("  %-9s %zu page(s), %.2f MB allocated, %.3f MB used by glyphs\n", name, atlas.pageCount(),
                megabytes(pageBytes * atlas.pageCount()), megabytes(atlas.usedTexels() * atlas.bytesPerTexel()));
}

// Generation time and memory, measured on fresh caches so earlier work
// doesn't hide any: what it costs to get ASCII ready at the shown sizes.
void measureGeneration(const text::Font& font, const Settings& settings)
{
    using Clock = std::chrono::steady_clock;
    std::printf("Generation (printable ASCII, fresh caches, %gx density):\n", settings.density);

    text::MsdfGlyphCache msdf(font);
    Clock::time_point start = Clock::now();
    msdf.preloadAscii();
    double msdfMs = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    std::printf("  MSDF      %.1f ms for 95 glyphs (%.0f us each), once for every size\n", msdfMs, msdfMs * 1000.0 / 95);

    text::CoverageGlyphCache coverage(font);
    start = Clock::now();
    for (float base : sizes)
    {
        coverage.preloadAscii(base * settings.density);
    }
    double coverageMs = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    uint32_t images = 95 * text::subpixelSteps * static_cast<uint32_t>(std::size(sizes));
    std::printf("  coverage  %.1f ms for %u images (%.1f us each): 95 glyphs x %u steps x %zu sizes\n", coverageMs,
                images, coverageMs * 1000.0 / images, text::subpixelSteps, std::size(sizes));
    std::printf("Atlas memory for the same:\n");
    printAtlas("MSDF", msdf.atlas());
    printAtlas("coverage", coverage.atlas());
}

} // namespace

int main(int argc, char** argv)
{
    bool measureAndQuit = argc > 1 && std::string_view(argv[1]) == "--measure";
    if (Result<void> started = platform::initialize(); !started)
    {
        logError("{}", started.error().message);
        return EXIT_FAILURE;
    }
    int exitCode = EXIT_FAILURE;
    {
        Result<text::Font> font = text::Font::loadFile(OSMIUM_ASSETS_DIR "/fonts/JetBrainsMono-Regular.ttf");
        Result<platform::Window> window = platform::Window::create({.title = "textlab", .width = 1500, .height = 820});
        Result<platform::NativeWindowHandle> handle =
            window ? window->nativeHandle() : std::unexpected(window.error());
        Result<std::unique_ptr<render::Renderer>> created =
            handle ? render::Renderer::create() : std::unexpected(handle.error());
        Result<std::unique_ptr<render::WindowRenderer>> createdWindow =
            created ? render::WindowRenderer::create(**created, *handle, window->pixelSize())
                    : std::unexpected(created.error());
        if (!font || !createdWindow)
        {
            logError("{}", !font ? font.error().message : createdWindow.error().message);
            platform::shutdown();
            return EXIT_FAILURE;
        }
        render::Renderer& renderer = **created;
        render::WindowRenderer& windowRenderer = **createdWindow;

        TextLab lab(*font, renderer);
        renderer.setDistanceFieldRange(lab.msdf.range());
        lab.msdf.preloadAscii();
        render::DrawList list;
        Settings settings;
        std::optional<std::pair<float, float>> mouse;

        // Draws one frame of `scene`: lay out, then queue the atlases'
        // changes for upload.
        auto drawScene = [&](Scene scene) -> Result<render::FrameOutcome> {
            platform::PixelSize size = window->pixelSize();
            layoutScene(lab, list, scene, settings, size);
            if (lab.failure)
            {
                return std::unexpected(*lab.failure);
            }
            if (Result<void> uploaded = lab.coverageTextures.upload(lab.coverage.atlas()); !uploaded)
            {
                return std::unexpected(uploaded.error());
            }
            if (Result<void> uploaded = lab.msdfTextures.upload(lab.msdf.atlas()); !uploaded)
            {
                return std::unexpected(uploaded.error());
            }

            // The magnifier shows the pixels around the mouse, and sits
            // beside it, on whichever side has room.
            std::optional<render::Magnifier> magnifier;
            if (settings.magnifier && mouse && size.width > 0 && size.height > 0)
            {
                uint32_t viewSize = 360; // pixels on screen, each side
                uint32_t source = std::max(1u, viewSize / settings.zoom);
                source = std::min({source, size.width, size.height});
                auto clampTo = [](float value, uint32_t limit) {
                    return static_cast<uint32_t>(std::clamp(value, 0.0f, static_cast<float>(limit)));
                };
                uint32_t sx = clampTo(mouse->first - source / 2.0f, size.width - source);
                uint32_t sy = clampTo(mouse->second - source / 2.0f, size.height - source);
                uint32_t shown = source * settings.zoom;
                float gap = 24.0f;
                float vx = mouse->first + gap + shown <= size.width ? mouse->first + gap : mouse->first - gap - shown;
                float vy = mouse->second + gap + shown <= size.height ? mouse->second + gap
                                                                      : mouse->second - gap - shown;
                magnifier = render::Magnifier{sx, sy, source, source, clampTo(vx, size.width - std::min(shown, size.width)),
                                              clampTo(vy, size.height - std::min(shown, size.height)), settings.zoom};
            }
            windowRenderer.setMagnifier(magnifier);
            (void)windowRenderer.waitForFrame(std::chrono::seconds{1}); // nothing here needs the newest input
            return windowRenderer.drawFrame(size, background, list);
        };

        // GPU time per frame for one scene: the average over many frames,
        // after a few to settle.
        auto measureGpu = [&](Scene scene) -> Result<double> {
            constexpr int settle = 5;
            constexpr int frames = 90;
            uint64_t total = 0;
            int counted = 0;
            for (int i = 0; i < settle + frames + 2; ++i) // +2: timings arrive two frames late
            {
                Result<render::FrameOutcome> frame = drawScene(scene);
                if (!frame)
                {
                    return std::unexpected(frame.error());
                }
                if (i >= settle + 2 && windowRenderer.lastGpuDrawTime() > 0)
                {
                    total += windowRenderer.lastGpuDrawTime();
                    ++counted;
                }
            }
            return counted > 0 ? static_cast<double>(total) / counted / 1000.0 : 0.0; // microseconds
        };

        auto measure = [&]() -> Result<void> {
            printSettings(settings, renderer.currentBlendSpace());
            measureGeneration(*font, settings);
            bool magnified = settings.magnifier;
            settings.magnifier = false; // its extra pass isn't part of either method
            std::printf("GPU time per frame (average of 90 frames, this window size):\n");
            const std::pair<Scene, const char*> scenes[] = {
                {Scene::Empty, "clear only"}, {Scene::MsdfOnly, "MSDF"}, {Scene::CoverageOnly, "coverage"}};
            double empty = 0.0;
            for (const auto& [scene, name] : scenes)
            {
                Result<double> us = measureGpu(scene);
                if (!us)
                {
                    settings.magnifier = magnified;
                    return std::unexpected(us.error());
                }
                if (scene == Scene::Empty)
                {
                    empty = *us;
                    std::printf("  %-9s %7.1f us\n", name, *us);
                }
                else
                {
                    std::printf("  %-9s %7.1f us (%.1f us for the text, %zu glyph quads)\n", name, *us, *us - empty,
                                list.quads().size() - 1);
                }
                std::fflush(stdout);
            }
            settings.magnifier = magnified;
            return {};
        };

        printHelp();
        printSettings(settings, renderer.currentBlendSpace());
        // --measure: once, then quit (by skipping the loop, so the window
        // and renderer are destroyed before the platform shuts down).
        bool running = true;
        if (measureAndQuit)
        {
            Result<void> measured = drawScene(Scene::Comparison).and_then([&](render::FrameOutcome) { return measure(); });
            if (!measured)
            {
                logError("{}", measured.error().message);
            }
            exitCode = measured ? EXIT_SUCCESS : EXIT_FAILURE;
            running = false;
        }
        else
        {
            exitCode = EXIT_SUCCESS;
        }

        bool needsRedraw = true;
        while (running)
        {
            for (int attempt = 0; attempt < 2 && needsRedraw; ++attempt)
            {
                Result<render::FrameOutcome> frame = drawScene(Scene::Comparison);
                if (!frame)
                {
                    logError("{}", frame.error().message);
                    exitCode = EXIT_FAILURE;
                    running = false;
                    break;
                }
                needsRedraw = *frame == render::FrameOutcome::Retry;
            }
            if (!running)
            {
                break;
            }

            bool settingsChanged = false;
            bool measureRequested = false;
            auto handleEvent = [&](const platform::Event& event) {
                switch (event.type)
                {
                case platform::EventType::CloseRequested:
                case platform::EventType::Quit:
                    running = false;
                    break;
                case platform::EventType::Resized:
                case platform::EventType::Exposed:
                case platform::EventType::Restored:
                    needsRedraw = true;
                    break;
                case platform::EventType::Hidden:
                case platform::EventType::Minimized:
                case platform::EventType::Maximized:
                case platform::EventType::KeyUp:
                case platform::EventType::Wheel:
                case platform::EventType::SystemThemeChanged:
                    break;
                case platform::EventType::DisplayScaleChanged:
                case platform::EventType::TasksPosted:
                case platform::EventType::TextInput:
                case platform::EventType::MouseDown:
                case platform::EventType::MouseUp:
                case platform::EventType::FocusGained:
                case platform::EventType::FocusLost:
                case platform::EventType::DragMoved:
                case platform::EventType::DragDropped:
                case platform::EventType::DragCancelled:
                    break;
                case platform::EventType::MouseMoved:
                    mouse = std::pair(event.x, event.y);
                    needsRedraw = needsRedraw || settings.magnifier;
                    break;
                case platform::EventType::MouseLeft:
                    mouse.reset();
                    needsRedraw = needsRedraw || settings.magnifier;
                    break;
                case platform::EventType::KeyDown:
                    switch (event.key)
                    {
                    case platform::Key::Escape:
                        running = false;
                        break;
                    case platform::Key::F:
                        settings.flipped = !settings.flipped;
                        settingsChanged = true;
                        break;
                    case platform::Key::L:
                        renderer.setBlendSpace(renderer.currentBlendSpace() == render::BlendSpace::Srgb
                                                   ? render::BlendSpace::Linear
                                                   : render::BlendSpace::Srgb);
                        settingsChanged = true;
                        break;
                    case platform::Key::D:
                        settings.density = settings.density == 1.0f ? 2.0f : 1.0f;
                        settingsChanged = true;
                        break;
                    case platform::Key::M:
                        settings.magnifier = !settings.magnifier;
                        settingsChanged = true;
                        break;
                    case platform::Key::Minus:
                        settings.zoom = std::max(2u, settings.zoom / 2);
                        settingsChanged = true;
                        break;
                    case platform::Key::Equals:
                        settings.zoom = std::min(32u, settings.zoom * 2);
                        settingsChanged = true;
                        break;
                    case platform::Key::T:
                        measureRequested = !event.repeat;
                        break;
                    default:
                        break;
                    }
                    break;
                }
            };
            handleEvent(platform::waitEvent());
            while (std::optional<platform::Event> event = platform::pollEvent())
            {
                handleEvent(*event);
            }
            if (settingsChanged)
            {
                printSettings(settings, renderer.currentBlendSpace());
                needsRedraw = true;
            }
            if (measureRequested && running)
            {
                if (Result<void> measured = measure(); !measured)
                {
                    logError("{}", measured.error().message);
                    exitCode = EXIT_FAILURE;
                    break;
                }
                needsRedraw = true;
            }
        }
    }
    platform::shutdown();
    return exitCode;
}
