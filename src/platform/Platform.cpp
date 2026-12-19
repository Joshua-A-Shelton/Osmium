#include "platform/Platform.h"

#include <SDL3/SDL.h>

#include <format>
#include <string_view>

namespace osmium::platform {

Result<void> initialize()
{
    if (!SDL_Init(SDL_INIT_VIDEO))
    {
        return fail(ErrorCode::Platform, std::format("SDL_Init failed: {}", SDL_GetError()));
    }
    return {};
}

void shutdown()
{
    SDL_Quit();
}

// --- Window -----------------------------------------------------------------

Result<Window> Window::create(const WindowDesc& desc)
{
    // HIGH_PIXEL_DENSITY: on high-DPI displays, give us the full pixel
    // resolution instead of a scaled-up low-resolution surface.
    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    SDL_Window* window = SDL_CreateWindow(desc.title.c_str(), desc.width, desc.height, flags);
    if (!window)
    {
        return fail(ErrorCode::Platform, std::format("SDL_CreateWindow failed: {}", SDL_GetError()));
    }
    return Window(window);
}

Window::Window(SDL_Window* sdlWindow)
    : window(sdlWindow)
{}

Window::Window(Window&& other) noexcept
    : window(other.window)
{
    other.window = nullptr; // the moved-from Window no longer owns it
}

Window& Window::operator=(Window&& other) noexcept
{
    if (this != &other)
    {
        if (window)
        {
            SDL_DestroyWindow(window);
        }
        window = other.window;
        other.window = nullptr;
    }
    return *this;
}

Window::~Window()
{
    if (window)
    {
        SDL_DestroyWindow(window);
    }
}

Result<NativeWindowHandle> Window::nativeHandle() const
{
    // SDL exposes each windowing system's handles as window properties; which
    // ones exist depends on the video driver SDL picked at startup.
    SDL_PropertiesID properties = SDL_GetWindowProperties(window);
    std::string_view driver = SDL_GetCurrentVideoDriver();

    NativeWindowHandle handle;
    if (driver == "wayland")
    {
        handle.system = WindowSystem::Wayland;
        handle.display = SDL_GetPointerProperty(properties, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr);
        handle.window = reinterpret_cast<uint64_t>(
            SDL_GetPointerProperty(properties, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr));
    }
    else if (driver == "x11")
    {
        handle.system = WindowSystem::X11;
        handle.display = SDL_GetPointerProperty(properties, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr);
        handle.window = static_cast<uint64_t>(SDL_GetNumberProperty(properties, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0));
    }
    else if (driver == "windows")
    {
        handle.system = WindowSystem::Win32;
        handle.display = SDL_GetPointerProperty(properties, SDL_PROP_WINDOW_WIN32_INSTANCE_POINTER, nullptr);
        handle.window = reinterpret_cast<uint64_t>(
            SDL_GetPointerProperty(properties, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
    }
    else
    {
        // macOS (Cocoa) comes later (spec §3); it needs a CAMetalLayer.
        return fail(ErrorCode::Platform, std::format("unsupported video driver '{}'", driver));
    }

    if (handle.window == 0)
    {
        return fail(ErrorCode::Platform, std::format("no native window handle from the '{}' driver", driver));
    }
    return handle;
}

PixelSize Window::pixelSize() const
{
    int width = 0;
    int height = 0;
    SDL_GetWindowSizeInPixels(window, &width, &height);
    return {static_cast<uint32_t>(width), static_cast<uint32_t>(height)};
}

// --- Events -----------------------------------------------------------------

namespace {

// Maps an SDL event to one of ours, or nothing for events Osmium ignores.
std::optional<Event> translate(const SDL_Event& event)
{
    switch (event.type)
    {
    case SDL_EVENT_QUIT:
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        return Event{EventType::Quit};
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        return Event{EventType::Resized};
    case SDL_EVENT_WINDOW_EXPOSED:
        return Event{EventType::Exposed};
    case SDL_EVENT_WINDOW_MINIMIZED:
        return Event{EventType::Minimized};
    case SDL_EVENT_WINDOW_RESTORED:
        return Event{EventType::Restored};
    default:
        return std::nullopt;
    }
}

} // namespace

Event waitEvent()
{
    SDL_Event event;
    while (SDL_WaitEvent(&event))
    {
        if (std::optional<Event> translated = translate(event))
        {
            return *translated;
        }
    }
    // SDL_WaitEvent only fails if SDL itself is broken; treat it as a quit
    // rather than spinning.
    return Event{EventType::Quit};
}

std::optional<Event> pollEvent()
{
    SDL_Event event;
    while (SDL_PollEvent(&event))
    {
        if (std::optional<Event> translated = translate(event))
        {
            return translated;
        }
    }
    return std::nullopt;
}

} // namespace osmium::platform
