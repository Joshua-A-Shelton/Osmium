#pragma once

// The platform layer (spec §6.3): Osmium's only contact with SDL3. Other
// modules use these types and never include SDL headers, so SDL could be
// replaced here without touching them.

#include "core/Error.h"

#include <cstdint>
#include <optional>
#include <string>

struct SDL_Window;

namespace osmium::platform {

// Starts and stops SDL's video subsystem. Call once, from the main thread,
// before creating any window; shutdown() after destroying the last one.
Result<void> initialize();
void shutdown();

// Which windowing system a native handle belongs to. The renderer turns this
// into Slag's NativeWindow; platform itself doesn't depend on Slag.
enum class WindowSystem
{
    Win32,
    X11,
    Wayland,
};

// The OS-level handles behind a window, for creating a swapchain.
struct NativeWindowHandle
{
    WindowSystem system = WindowSystem::Win32;
    void* display = nullptr; // Win32: HINSTANCE, X11: Display*, Wayland: wl_display*
    uint64_t window = 0;     // Win32: HWND, X11: Window, Wayland: wl_surface*
};

// A window's drawable size in physical pixels (not scaled by DPI).
struct PixelSize
{
    uint32_t width = 0;
    uint32_t height = 0;
};

struct WindowDesc
{
    std::string title;
    // In logical units: on a 2x display the window is twice as many pixels.
    int width = 1280;
    int height = 800;
};

class Window
{
public:
    static Result<Window> create(const WindowDesc& desc);

    // A Window owns its SDL window: it can be moved but not copied, and
    // destroys the SDL window when it goes away.
    Window(Window&& other) noexcept;
    Window& operator=(Window&& other) noexcept;
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;
    ~Window();

    Result<NativeWindowHandle> nativeHandle() const;
    PixelSize pixelSize() const;

private:
    explicit Window(SDL_Window* sdlWindow);

    SDL_Window* window = nullptr;
};

// The events Osmium reacts to so far. SDL has many more; waitEvent() skips
// the ones that aren't listed here.
enum class EventType
{
    Quit,      // the user closed the window or the app was asked to quit
    Resized,   // the drawable size in pixels changed
    Exposed,   // the window's contents were lost and must be drawn again
    Minimized, // hidden: don't draw until Restored
    Restored,
};

struct Event
{
    EventType type;
};

// Sleeps until an event arrives and returns it. This is what makes an idle
// editor use no CPU: the main thread blocks here between events.
Event waitEvent();

// Returns the next pending event without sleeping, or nothing if none is
// waiting. Used to drain a burst of events before drawing once.
std::optional<Event> pollEvent();

} // namespace osmium::platform
