#include "platform/Platform.h"

#include <SDL3/SDL.h>

#include "core/File.h"
#include "core/Log.h"
#include "platform/DesktopDrag.h"
#if defined(OSMIUM_WAYLAND_DRAG)
#include "platform/WaylandDrag.h"
#endif

#include <algorithm>
#include <cstdlib>
#include <deque>
#include <format>
#include <mutex>
#include <string_view>
#include <utility>
#include <vector>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
// After windows.h, which it needs.
#include <dwmapi.h>
#undef near // from 16-bit days
#endif

namespace osmium::platform {

namespace {

// The SDL event type that wakes the main thread for posted tasks.
uint32_t tasksPostedEvent = 0;

std::mutex postedMutex;
std::vector<std::function<void()>> postedTasks;
bool wakePending = false; // a TasksPosted event is queued and not yet handled

} // namespace

// --- Clicks on the app's own title bar ----------------------------------------

// The system moves the window when the left button is pressed in the move
// area. On Wayland, SDL starts that and doesn't tell us, so half of a double
// click is never seen. What does show is the pointer: it leaves the window
// at the press, as the compositor takes over, and is back in the same place
// at the release. SDL then asks what's there. Until the time for a double
// click is up, the answer is "nothing special", so that a second press
// arrives as an ordinary event.
//
// A drag looks the same as a click: the window moves along, so the pointer
// is back in the same place in it. Only the time tells them apart, so a
// press that's held for longer than a click doesn't count.
//
// SDL only asks when the pointer moves. So if it stays exactly where it is
// for longer than that and is then pressed, the window doesn't move; it
// takes another try. (Tried on KWin 6.8.)
struct Window::TitleBarState
{
    std::function<bool(float, float)> moveArea;
    bool own = false;
    bool overMoveArea = false; // what SDL was last told
    SDL_Point at = {};         // and for which point
    uint64_t pressedAt = 0;    // when the window began to be moved, in ms; 0 for not lately
    bool released = false;     // the pointer has been back since
};

namespace {

constexpr uint64_t doubleClickTime = 500; // ms, and
constexpr uint64_t longestClick = 250;    // ms from press to release; held longer, it's a drag
constexpr int doubleClickRadius = 8;      // logical pixels: SDL's own limits are close to these
constexpr int resizeEdge = 5;             // logical pixels, inside the window
constexpr int resizeCorner = 14;          // along the edges
constexpr const char* titleBarProperty = "osmium.titleBar";

} // namespace

struct TitleBarEvents
{
    using State = Window::TitleBarState;

    static State* of(SDL_WindowID id)
    {
        SDL_Window* window = SDL_GetWindowFromID(id);
        return window ? static_cast<State*>(
                            SDL_GetPointerProperty(SDL_GetWindowProperties(window), titleBarProperty, nullptr))
                      : nullptr;
    }

    static bool pressedLately(const State& state)
    {
        return state.pressedAt != 0 && SDL_GetTicks() - state.pressedAt < doubleClickTime;
    }

    static SDL_HitTestResult SDLCALL hitTest(SDL_Window* window, const SDL_Point* point, void* data)
    {
        State& state = *static_cast<State*>(data);
        state.overMoveArea = false;
        if (!(SDL_GetWindowFlags(window) & (SDL_WINDOW_MAXIMIZED | SDL_WINDOW_FULLSCREEN)))
        {
            if (SDL_HitTestResult edge = edgeAt(window, *point); edge != SDL_HITTEST_NORMAL)
            {
                return edge;
            }
        }
        float density = SDL_GetWindowPixelDensity(window);
        float x = static_cast<float>(point->x) * density;
        float y = static_cast<float>(point->y) * density;
        if (!state.moveArea || !state.moveArea(x, y))
        {
            return SDL_HITTEST_NORMAL;
        }
        if (state.pressedAt != 0 && !state.released)
        {
            state.released = true;
            if (SDL_GetTicks() - state.pressedAt > longestClick)
            {
                state.pressedAt = 0;
            }
        }
        bool near = std::abs(point->x - state.at.x) <= doubleClickRadius &&
                    std::abs(point->y - state.at.y) <= doubleClickRadius;
        if (near && pressedLately(state))
        {
            return SDL_HITTEST_NORMAL;
        }
        state.pressedAt = 0;
        state.overMoveArea = true;
        state.at = *point;
        return SDL_HITTEST_DRAGGABLE;
    }

    static SDL_HitTestResult edgeAt(SDL_Window* window, SDL_Point point)
    {
        int width = 0;
        int height = 0;
        SDL_GetWindowSize(window, &width, &height);
        int right = width - 1 - point.x;
        int bottom = height - 1 - point.y;
        if (std::min({point.x, point.y, right, bottom}) >= resizeEdge)
        {
            return SDL_HITTEST_NORMAL;
        }
        // On an edge; near its end, it's the corner.
        bool isLeft = point.x < resizeCorner;
        bool isRight = right < resizeCorner;
        if (point.y < resizeCorner && (isLeft || isRight))
        {
            return isLeft ? SDL_HITTEST_RESIZE_TOPLEFT : SDL_HITTEST_RESIZE_TOPRIGHT;
        }
        if (bottom < resizeCorner && (isLeft || isRight))
        {
            return isLeft ? SDL_HITTEST_RESIZE_BOTTOMLEFT : SDL_HITTEST_RESIZE_BOTTOMRIGHT;
        }
        return point.y < resizeEdge ? SDL_HITTEST_RESIZE_TOP
               : bottom < resizeEdge ? SDL_HITTEST_RESIZE_BOTTOM
               : isLeft             ? SDL_HITTEST_RESIZE_LEFT
                                    : SDL_HITTEST_RESIZE_RIGHT;
    }

    // Sees events as they happen, before they're taken off the queue: the
    // next hit test may come first.
    static bool SDLCALL watch(void*, SDL_Event* event)
    {
        if (event->type == SDL_EVENT_WINDOW_MOUSE_LEAVE)
        {
            State* state = of(event->window.windowID);
            if (state && state->own && state->overMoveArea)
            {
                state->overMoveArea = false;
                state->pressedAt = SDL_GetTicks();
                state->released = false;
            }
        }
        return true;
    }

    // Whether this press is the second of a double click in the move area.
    static bool isSecondPress(const SDL_MouseButtonEvent& button)
    {
        State* state = of(button.windowID);
        if (!state || !state->own || button.button != SDL_BUTTON_LEFT || !pressedLately(*state))
        {
            return false;
        }
        state->pressedAt = 0;
        float density = SDL_GetWindowPixelDensity(SDL_GetWindowFromID(button.windowID));
        return state->moveArea && state->moveArea(button.x * density, button.y * density);
    }
};

Result<void> initialize()
{
    // A kill signal (SIGTERM, or Ctrl+C in the terminal) ends Osmium at once.
    // By default SDL turns it into a quit event, and the unsaved-changes
    // question that brings up would leave the process waiting for an answer.
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    // Closing the main window quits. By default SDL adds a quit event of its
    // own to the last window's, which would ask about unsaved changes twice.
    SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, "0");
    // The click that brings a window to the front is an ordinary one too. By
    // default SDL keeps it to itself, and then a tab in a window behind
    // couldn't be dragged at the first try.
    SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
    // An empty locale variable means "not set", but SDL takes it as the name
    // of a locale, finds no Compose file for it, and dead keys stop working.
    // Removed from SDL's own copy of the environment, not the process's.
    for (const char* name : {"LC_ALL", "LC_CTYPE", "LANG"})
    {
        const char* value = SDL_getenv(name);
        if (value && *value == '\0')
        {
            SDL_UnsetEnvironmentVariable(SDL_GetEnvironment(), name);
        }
    }
    if (!SDL_Init(SDL_INIT_VIDEO))
    {
        return fail(ErrorCode::Platform, std::format("SDL_Init failed: {}", SDL_GetError()));
    }
    tasksPostedEvent = SDL_RegisterEvents(1);
    if (tasksPostedEvent == 0)
    {
        return fail(ErrorCode::Platform, "SDL_RegisterEvents failed");
    }
    // Elsewhere the system sees double clicks on a title bar by itself.
    if (std::string_view(SDL_GetCurrentVideoDriver()) == "wayland")
    {
        SDL_AddEventWatch(TitleBarEvents::watch, nullptr);
    }
#if defined(OSMIUM_WAYLAND_DRAG)
    wayland::start();
#endif
    return {};
}

void shutdown()
{
#if defined(OSMIUM_WAYLAND_DRAG)
    wayland::stop();
#endif
    SDL_Quit();
}

// --- Window -----------------------------------------------------------------

namespace {

// All of it on the screen, if it fits there.
void moveToPointer(SDL_Window* window, int width, int height)
{
    constexpr int fromLeft = 60; // where in the window the pointer is then
    constexpr int fromTop = 15;
    float x = 0;
    float y = 0;
    SDL_GetGlobalMouseState(&x, &y);
    SDL_Point pointer = {static_cast<int>(x), static_cast<int>(y)};
    SDL_Point corner = {pointer.x - fromLeft, pointer.y - fromTop};
    SDL_Rect screen = {};
    if (SDL_GetDisplayUsableBounds(SDL_GetDisplayForPoint(&pointer), &screen))
    {
        corner.x = std::max(screen.x, std::min(corner.x, screen.x + screen.w - width));
        corner.y = std::max(screen.y, std::min(corner.y, screen.y + screen.h - height));
    }
    SDL_SetWindowPosition(window, corner.x, corner.y);
}

} // namespace

Result<Window> Window::create(const WindowDesc& desc)
{
    // HIGH_PIXEL_DENSITY: on high-DPI displays, give us the full pixel
    // resolution instead of a scaled-up low-resolution surface.
    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (desc.ownTitleBar)
    {
        flags |= SDL_WINDOW_BORDERLESS;
    }
#if !defined(_WIN32)
    flags |= desc.transparent ? SDL_WINDOW_TRANSPARENT : 0;
#endif
    bool atPointer = desc.atPointer && std::string_view(SDL_GetCurrentVideoDriver()) != "wayland";
    if (atPointer)
    {
        flags |= SDL_WINDOW_HIDDEN; // until it's in its place
    }
    SDL_Window* window = SDL_CreateWindow(desc.title.c_str(), desc.width, desc.height, flags);
    if (!window)
    {
        return fail(ErrorCode::Platform, std::format("SDL_CreateWindow failed: {}", SDL_GetError()));
    }
    Window created(window);
    created.setOwnTitleBar(desc.ownTitleBar);
    if (desc.maximized)
    {
        SDL_MaximizeWindow(window);
    }
    if (atPointer)
    {
        moveToPointer(window, desc.width, desc.height);
        SDL_ShowWindow(window);
    }
    return created;
}

Window::Window(SDL_Window* sdlWindow)
    : window(sdlWindow), titleBar(std::make_unique<TitleBarState>())
{
    SDL_SetPointerProperty(SDL_GetWindowProperties(window), titleBarProperty, titleBar.get());
}

Window::Window(Window&& other) noexcept
    : window(std::exchange(other.window, nullptr)), // the moved-from Window no longer owns it
      titleBar(std::move(other.titleBar))
{
}

Window& Window::operator=(Window&& other) noexcept
{
    if (this != &other)
    {
        destroy();
        window = std::exchange(other.window, nullptr);
        titleBar = std::move(other.titleBar);
    }
    return *this;
}

Window::~Window()
{
    destroy();
}

void Window::destroy()
{
    if (window)
    {
        SDL_DestroyWindow(window);
        window = nullptr;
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

    handle.transparent = (SDL_GetWindowFlags(window) & SDL_WINDOW_TRANSPARENT) != 0;
    if (handle.window == 0)
    {
        return fail(ErrorCode::Platform, std::format("no native window handle from the '{}' driver", driver));
    }
    return handle;
}

uint32_t Window::id() const
{
    return SDL_GetWindowID(window);
}

void Window::setTitle(const std::string& title)
{
    SDL_SetWindowTitle(window, title.c_str());
}

void Window::setOwnTitleBar(bool own)
{
    if (own == titleBar->own)
    {
        return;
    }
    titleBar->own = own;
    if (!SDL_SetWindowBordered(window, !own) ||
        !SDL_SetWindowHitTest(window, own ? TitleBarEvents::hitTest : nullptr, titleBar.get()))
    {
        logWarning("couldn't change the title bar: {}", SDL_GetError());
    }
}

bool Window::setSystemCorners([[maybe_unused]] bool round, [[maybe_unused]] uint32_t borderColor)
{
#if defined(_WIN32)
    HWND handle = static_cast<HWND>(
        SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
    DWM_WINDOW_CORNER_PREFERENCE corners = round ? DWMWCP_ROUND : DWMWCP_DONOTROUND;
    // Windows 10 doesn't know these.
    bool done = SUCCEEDED(DwmSetWindowAttribute(handle, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof(corners)));
    COLORREF color = RGB(borderColor >> 16 & 0xFF, borderColor >> 8 & 0xFF, borderColor & 0xFF);
    color = round ? color : DWMWA_COLOR_DEFAULT;
    DwmSetWindowAttribute(handle, DWMWA_BORDER_COLOR, &color, sizeof(color));
    return done && round;
#else
    return false;
#endif
}

void Window::setMoveArea(std::function<bool(float x, float y)> contains)
{
    titleBar->moveArea = std::move(contains);
}

void Window::setOpacity(float opacity)
{
    SDL_SetWindowOpacity(window, opacity);
}

void Window::raise()
{
    SDL_RaiseWindow(window);
}

void Window::minimize()
{
    SDL_MinimizeWindow(window);
}

void Window::resize(int width, int height, bool maximized)
{
    if (isMaximized())
    {
        return; // as the user has it
    }
    SDL_SetWindowSize(window, width, height);
    if (maximized)
    {
        SDL_MaximizeWindow(window);
    }
}

void Window::toggleMaximized()
{
    isMaximized() ? SDL_RestoreWindow(window) : SDL_MaximizeWindow(window);
}

bool Window::isMaximized() const
{
    return (SDL_GetWindowFlags(window) & SDL_WINDOW_MAXIMIZED) != 0;
}

void Window::showSystemMenu(float x, float y)
{
    float density = SDL_GetWindowPixelDensity(window);
    density = density > 0.0f ? density : 1.0f;
    SDL_ShowWindowSystemMenu(window, static_cast<int>(x / density), static_cast<int>(y / density));
}

void Window::startTextInput()
{
    if (!SDL_StartTextInput(window))
    {
        logWarning("couldn't start text input: {}", SDL_GetError());
    }
}

void Window::setTextInputArea(float x, float y, float width, float height)
{
    // SDL wants logical units; ours are physical pixels.
    float density = SDL_GetWindowPixelDensity(window);
    if (density <= 0.0f)
    {
        density = 1.0f;
    }
    SDL_Rect area = {static_cast<int>(x / density), static_cast<int>(y / density),
                     std::max(1, static_cast<int>(width / density)), std::max(1, static_cast<int>(height / density))};
    SDL_SetTextInputArea(window, &area, 0);
}

// Gives the dialog and message-box functions the SDL window inside a Window.
struct WindowAccess
{
    static SDL_Window* sdl(const Window& window)
    {
        return window.window;
    }
};

PixelSize Window::logicalSize() const
{
    int width = 0;
    int height = 0;
    SDL_GetWindowSize(window, &width, &height);
    return {static_cast<uint32_t>(std::max(width, 0)), static_cast<uint32_t>(std::max(height, 0))};
}

float Window::displayScale() const
{
    float scale = SDL_GetWindowDisplayScale(window);
    return scale > 0.0f ? scale : 1.0f;
}

std::chrono::nanoseconds Window::refreshInterval() const
{
    const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window));
    if (!mode || mode->refresh_rate <= 0.0f)
    {
        return {};
    }
    return std::chrono::nanoseconds(static_cast<int64_t>(1e9 / static_cast<double>(mode->refresh_rate)));
}

PixelSize Window::pixelSize() const
{
    int width = 0;
    int height = 0;
    SDL_GetWindowSizeInPixels(window, &width, &height);
    return {static_cast<uint32_t>(width), static_cast<uint32_t>(height)};
}

// --- Dragging a window onto others ------------------------------------------

namespace {

std::deque<Event> dragEvents; // not handed out yet

// Nothing wakes SDL for a drag, so while there is one, it's looked at this
// often.
constexpr std::chrono::milliseconds dragInterval{4};

bool isDraggingWindow()
{
#if defined(OSMIUM_WAYLAND_DRAG)
    if (wayland::isDragging())
    {
        return true;
    }
#endif
    return desktop::isDragging();
}

void updateDrag()
{
#if defined(OSMIUM_WAYLAND_DRAG)
    wayland::dispatch(dragEvents);
#endif
    desktop::update(dragEvents);
}

// To be called when SDL has nothing more.
std::optional<Event> nextDragEvent()
{
    updateDrag();
    if (dragEvents.empty())
    {
        return std::nullopt;
    }
    Event event = std::move(dragEvents.front());
    dragEvents.pop_front();
    return event;
}

} // namespace

bool canDragWindows()
{
    if (std::string_view(SDL_GetCurrentVideoDriver()) != "wayland")
    {
        return true;
    }
#if defined(OSMIUM_WAYLAND_DRAG)
    return wayland::canDrag();
#else
    return false;
#endif
}

bool startWindowDrag(const Window& from, const Window& carried, float x, float y)
{
    SDL_Window* window = WindowAccess::sdl(carried);
    float density = std::max(SDL_GetWindowPixelDensity(window), 0.01f);
    int grabX = static_cast<int>(x / density);
    int grabY = static_cast<int>(y / density);
    if (std::string_view(SDL_GetCurrentVideoDriver()) != "wayland")
    {
        return desktop::startDrag(window, grabX, grabY);
    }
#if defined(OSMIUM_WAYLAND_DRAG)
    updateDrag(); // the press it starts from may not have been seen yet
    return wayland::startDrag(WindowAccess::sdl(from), window, grabX, grabY);
#else
    static_cast<void>(from);
    return false;
#endif
}

// --- Events -----------------------------------------------------------------

namespace {

// Maps an SDL event to one of ours, or nothing for events Osmium ignores.
Key toKey(SDL_Keycode code)
{
    // Letters and digits are contiguous in SDL's key codes (they're the
    // characters' own codes), and so are they in Key.
    if (code >= SDLK_A && code <= SDLK_Z)
    {
        return static_cast<Key>(static_cast<uint16_t>(Key::A) + (code - SDLK_A));
    }
    if (code >= SDLK_0 && code <= SDLK_9)
    {
        return static_cast<Key>(static_cast<uint16_t>(Key::Digit0) + (code - SDLK_0));
    }
    if (code >= SDLK_F1 && code <= SDLK_F12)
    {
        return static_cast<Key>(static_cast<uint16_t>(Key::F1) + (code - SDLK_F1));
    }
    switch (code)
    {
    case SDLK_ESCAPE: return Key::Escape;
    case SDLK_RETURN: return Key::Enter;
    case SDLK_TAB: return Key::Tab;
    case SDLK_BACKSPACE: return Key::Backspace;
    case SDLK_DELETE: return Key::Delete;
    case SDLK_INSERT: return Key::Insert;
    case SDLK_SPACE: return Key::Space;
    case SDLK_LEFT: return Key::Left;
    case SDLK_RIGHT: return Key::Right;
    case SDLK_UP: return Key::Up;
    case SDLK_DOWN: return Key::Down;
    case SDLK_HOME: return Key::Home;
    case SDLK_END: return Key::End;
    case SDLK_PAGEUP: return Key::PageUp;
    case SDLK_PAGEDOWN: return Key::PageDown;
    case SDLK_KP_0: return Key::Digit0;
    case SDLK_MINUS:
    case SDLK_KP_MINUS: return Key::Minus;
    case SDLK_EQUALS:
    // Where + has a key of its own, it stands for the one that has = and + on
    // it elsewhere: "Ctrl+=" is meant as "Ctrl and plus".
    case SDLK_PLUS:
    case SDLK_KP_PLUS: return Key::Equals;
    case SDLK_LEFTBRACKET: return Key::LeftBracket;
    case SDLK_RIGHTBRACKET: return Key::RightBracket;
    case SDLK_SEMICOLON: return Key::Semicolon;
    case SDLK_APOSTROPHE: return Key::Apostrophe;
    case SDLK_COMMA: return Key::Comma;
    case SDLK_PERIOD: return Key::Period;
    case SDLK_SLASH: return Key::Slash;
    case SDLK_BACKSLASH: return Key::Backslash;
    case SDLK_GRAVE: return Key::Grave;
    default: return Key::Unknown;
    }
}

MouseButton toMouseButton(Uint8 button)
{
    switch (button)
    {
    case SDL_BUTTON_LEFT: return MouseButton::Left;
    case SDL_BUTTON_MIDDLE: return MouseButton::Middle;
    case SDL_BUTTON_RIGHT: return MouseButton::Right;
    default: return MouseButton::None;
    }
}

Modifiers toModifiers(SDL_Keymod mod)
{
    return {(mod & SDL_KMOD_SHIFT) != 0, (mod & SDL_KMOD_CTRL) != 0, (mod & SDL_KMOD_ALT) != 0,
            (mod & SDL_KMOD_GUI) != 0};
}

// SDL reports the pointer in logical units (scaled for DPI); everything
// else in Osmium works in physical pixels.
float pixelDensity(SDL_WindowID id)
{
    SDL_Window* window = SDL_GetWindowFromID(id);
    float density = window ? SDL_GetWindowPixelDensity(window) : 1.0f;
    return density > 0.0f ? density : 1.0f;
}

std::optional<Event> translateKind(const SDL_Event& event)
{
    switch (event.type)
    {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
    {
        Event result{event.type == SDL_EVENT_KEY_DOWN ? EventType::KeyDown : EventType::KeyUp};
        result.key = toKey(event.key.key);
        result.modifiers = toModifiers(event.key.mod);
        result.repeat = event.key.repeat;
        return result;
    }
    case SDL_EVENT_MOUSE_MOTION:
    {
        float density = pixelDensity(event.motion.windowID);
        Event result{EventType::MouseMoved};
        result.x = event.motion.x * density;
        result.y = event.motion.y * density;
        result.modifiers = toModifiers(SDL_GetModState()); // with Ctrl, names are links
        return result;
    }
    case SDL_EVENT_WINDOW_MOUSE_LEAVE:
        return Event{EventType::MouseLeft};
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
    {
        float density = pixelDensity(event.button.windowID);
        Event result{event.button.down ? EventType::MouseDown : EventType::MouseUp};
        result.button = toMouseButton(event.button.button);
        result.clicks = event.button.clicks;
        if (event.button.down && TitleBarEvents::isSecondPress(event.button))
        {
            result.clicks = 2;
        }
        result.x = event.button.x * density;
        result.y = event.button.y * density;
        result.modifiers = toModifiers(SDL_GetModState()); // Shift+click extends a selection
        return result;
    }
    case SDL_EVENT_TEXT_INPUT:
    {
        Event result{EventType::TextInput};
        result.text = event.text.text ? event.text.text : "";
        return result;
    }
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
        return Event{EventType::FocusGained};
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        return Event{EventType::FocusLost};
    case SDL_EVENT_MOUSE_WHEEL:
    {
        // SDL's y is positive when the wheel turns away from the user,
        // which scrolls up; ours is positive towards the end.
        float flip = event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1.0f : 1.0f;
        Event result{EventType::Wheel};
        result.wheelX = event.wheel.x * flip;
        result.wheelY = -event.wheel.y * flip;
        result.modifiers = toModifiers(SDL_GetModState()); // Shift+wheel scrolls sideways
        return result;
    }
    case SDL_EVENT_SYSTEM_THEME_CHANGED:
        return Event{EventType::SystemThemeChanged};
    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
        return Event{EventType::DisplayScaleChanged};
    case SDL_EVENT_QUIT:
        return Event{EventType::Quit};
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        return Event{EventType::CloseRequested};
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        return Event{EventType::Resized};
    case SDL_EVENT_WINDOW_EXPOSED:
        return Event{EventType::Exposed};
    case SDL_EVENT_WINDOW_OCCLUDED:
        return Event{EventType::Hidden};
    case SDL_EVENT_WINDOW_MINIMIZED:
        return Event{EventType::Minimized};
    case SDL_EVENT_WINDOW_RESTORED:
        return Event{EventType::Restored};
    case SDL_EVENT_WINDOW_MAXIMIZED:
        return Event{EventType::Maximized};
    default:
        if (event.type == tasksPostedEvent && tasksPostedEvent != 0)
        {
            return Event{EventType::TasksPosted};
        }
        return std::nullopt;
    }
}

bool isMouseEvent(EventType type)
{
    return type == EventType::MouseMoved || type == EventType::MouseDown || type == EventType::MouseUp;
}

std::optional<Event> translate(const SDL_Event& event)
{
    std::optional<Event> result = translateKind(event);
    if (result && isDraggingWindow())
    {
        if (isMouseEvent(result->type))
        {
            return std::nullopt;
        }
        if (result->type == EventType::KeyDown && result->key == Key::Escape)
        {
            desktop::cancel(dragEvents); // on Wayland the compositor sees to it
            return std::nullopt;
        }
    }
    if (result && result->type == EventType::FocusGained)
    {
        desktop::windowUsed(event.window.windowID);
    }
    if (result)
    {
        SDL_Window* window = SDL_GetWindowFromEvent(&event);
        result->window = window ? SDL_GetWindowID(window) : 0;
    }
    return result;
}

} // namespace

Event waitEvent()
{
    while (isDraggingWindow() || !dragEvents.empty())
    {
        if (std::optional<Event> next = waitEventFor(std::chrono::seconds(1)))
        {
            return *next;
        }
    }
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

std::optional<Event> waitEventFor(std::chrono::milliseconds timeout)
{
    auto deadline = std::chrono::steady_clock::now() + timeout;
    while (true)
    {
        auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
        // Rounded up, so a wait never ends a little early and spins.
        left = std::max(left + std::chrono::milliseconds(1), std::chrono::milliseconds(0));
        if (isDraggingWindow())
        {
            left = std::min(left, dragInterval);
        }
        SDL_Event event;
        if (SDL_WaitEventTimeout(&event, static_cast<Sint32>(left.count())))
        {
            if (std::optional<Event> translated = translate(event))
            {
                return translated;
            }
        }
        if (std::optional<Event> dragged = nextDragEvent())
        {
            return dragged;
        }
        if (std::chrono::steady_clock::now() >= deadline)
        {
            return std::nullopt;
        }
    }
}

void sleepUntil(std::chrono::steady_clock::time_point time)
{
    auto left = std::chrono::duration_cast<std::chrono::nanoseconds>(time - std::chrono::steady_clock::now());
    if (left.count() > 0)
    {
        SDL_DelayPrecise(static_cast<Uint64>(left.count()));
    }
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
    return nextDragEvent();
}

// --- Main-thread tasks and dialogs -----------------------------------------

void postToMainThread(std::function<void()> task)
{
    bool wake;
    {
        std::lock_guard lock(postedMutex);
        postedTasks.push_back(std::move(task));
        // One wake-up per batch: if an event is already queued, the tasks
        // posted since will run with it.
        wake = !wakePending;
        wakePending = true;
    }
    if (wake)
    {
        // SDL_PushEvent is safe from any thread. If it fails (SDL's queue
        // is full), say no event is queued, so the next post tries again;
        // otherwise every later task would wait forever.
        SDL_Event event = {};
        event.type = tasksPostedEvent;
        if (!SDL_PushEvent(&event))
        {
            logWarning("couldn't wake the main thread: {}", SDL_GetError());
            std::lock_guard lock(postedMutex);
            wakePending = false;
        }
    }
}

void runPostedTasks()
{
    std::vector<std::function<void()>> tasks;
    {
        std::lock_guard lock(postedMutex);
        tasks.swap(postedTasks);
        wakePending = false; // tasks posted from here on need a new event
    }
    // Outside the lock: a task may post more tasks.
    for (std::function<void()>& task : tasks)
    {
        task();
    }
}

namespace {

using DialogCallback = std::function<void(std::optional<std::filesystem::path>)>;

// SDL calls a dialog back with a plain function pointer and one void*: the
// callback travels in a heap copy, freed when SDL calls back.
void dialogFinished(void* userData, const char* const* files, int)
{
    auto* done = static_cast<DialogCallback*>(userData);
    std::optional<std::filesystem::path> chosen;
    if (!files)
    {
        logWarning("file dialog failed: {}", SDL_GetError());
    }
    else if (files[0])
    {
        // SDL gives UTF-8; u8path-style conversion keeps non-ASCII
        // names intact on every platform.
        std::string_view name = files[0];
        chosen = std::filesystem::path(std::u8string(name.begin(), name.end()));
    }
    // SDL may call this on any thread: run onDone on the main thread.
    postToMainThread([done, chosen] {
        (*done)(chosen);
        delete done;
    });
}

} // namespace

void showOpenFileDialog(const Window& parent, std::function<void(std::optional<std::filesystem::path>)> onDone)
{
    auto* callback = new DialogCallback(std::move(onDone));
    SDL_ShowOpenFileDialog(dialogFinished, callback, WindowAccess::sdl(parent), nullptr, 0, nullptr, false);
}

void showOpenFolderDialog(const Window& parent, std::function<void(std::optional<std::filesystem::path>)> onDone)
{
    auto* callback = new DialogCallback(std::move(onDone));
    SDL_ShowOpenFolderDialog(dialogFinished, callback, WindowAccess::sdl(parent), nullptr, false);
}

void showSaveFileDialog(const Window& parent, const std::filesystem::path& suggested,
                        std::function<void(std::optional<std::filesystem::path>)> onDone)
{
    auto* callback = new DialogCallback(std::move(onDone));
    std::u8string location = suggested.u8string();
    SDL_ShowSaveFileDialog(dialogFinished, callback, WindowAccess::sdl(parent), nullptr, 0,
                           location.empty() ? nullptr : reinterpret_cast<const char*>(location.c_str()));
}

size_t showMessageBox(const Window& parent, const std::string& title, const std::string& message,
                      std::span<const std::string> buttons, size_t defaultButton, size_t cancelButton)
{
    std::vector<SDL_MessageBoxButtonData> data;
    for (size_t i = 0; i < buttons.size(); ++i)
    {
        SDL_MessageBoxButtonFlags flags = 0;
        if (i == defaultButton)
        {
            flags |= SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT;
        }
        if (i == cancelButton)
        {
            flags |= SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT;
        }
        data.push_back({flags, static_cast<int>(i), buttons[i].c_str()});
    }
    SDL_MessageBoxData box = {};
    box.flags = SDL_MESSAGEBOX_WARNING | SDL_MESSAGEBOX_BUTTONS_LEFT_TO_RIGHT;
    box.window = WindowAccess::sdl(parent);
    box.title = title.c_str();
    box.message = message.c_str();
    box.numbuttons = static_cast<int>(data.size());
    box.buttons = data.data();
    int chosen = -1;
    if (!SDL_ShowMessageBox(&box, &chosen))
    {
        logWarning("couldn't show a message box: {}", SDL_GetError());
        return cancelButton;
    }
    // -1: closed without choosing.
    return chosen >= 0 && static_cast<size_t>(chosen) < buttons.size() ? static_cast<size_t>(chosen) : cancelButton;
}

void setPointerShape(PointerShape shape)
{
    // System cursors are made once and kept for the life of the program.
    static SDL_Cursor* arrow = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_DEFAULT);
    static SDL_Cursor* text = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_TEXT);
    static SDL_Cursor* hand = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_POINTER);
    static SDL_Cursor* sideways = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_EW_RESIZE);
    static SDL_Cursor* upDown = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_NS_RESIZE);
    SDL_Cursor* cursor = arrow;
    switch (shape)
    {
    case PointerShape::Arrow: break;
    case PointerShape::Text: cursor = text; break;
    case PointerShape::Hand: cursor = hand; break;
    case PointerShape::ResizeSideways: cursor = sideways; break;
    case PointerShape::ResizeUpDown: cursor = upDown; break;
    }
    if (cursor)
    {
        SDL_SetCursor(cursor);
    }
}

bool systemPrefersDark()
{
    return SDL_GetSystemTheme() != SDL_SYSTEM_THEME_LIGHT;
}

namespace {

// An environment variable with a path; empty if it's not set. SDL's getenv
// gives UTF-8 everywhere.
std::filesystem::path pathVariable(const char* name)
{
    const char* value = SDL_getenv(name);
    return std::filesystem::path(reinterpret_cast<const char8_t*>(value ? value : ""));
}

} // namespace

std::filesystem::path gitIgnoreFile()
{
    std::filesystem::path base = pathVariable("XDG_CONFIG_HOME"); // on Windows too
    if (base.empty())
    {
        base = pathVariable("HOME");
#if defined(_WIN32)
        base = base.empty() ? pathVariable("USERPROFILE") : base;
#endif
        base = base.empty() ? base : base / ".config";
    }
    return base.empty() ? base : base / "git" / "ignore";
}

std::filesystem::path configFolder()
{
#if defined(_WIN32)
    std::filesystem::path base = pathVariable("APPDATA");
#else
    std::filesystem::path base = pathVariable("XDG_CONFIG_HOME");
    if (!base.is_absolute()) // the standard says to ignore it then
    {
        base = pathVariable("HOME");
        base = base.empty() ? base : base / ".config";
    }
#endif
    return base.empty() ? base : base / "osmium";
}

std::vector<std::filesystem::path> fontFolders()
{
    std::vector<std::filesystem::path> folders;
    auto add = [&](std::filesystem::path base, const std::filesystem::path& inside) {
        if (base.is_absolute())
        {
            folders.push_back(std::move(base) / inside);
        }
    };
#if defined(_WIN32)
    add(pathVariable("LOCALAPPDATA"), "Microsoft/Windows/Fonts");
    add(pathVariable("SystemRoot"), "Fonts");
#else
    std::filesystem::path home = pathVariable("HOME");
    std::filesystem::path data = pathVariable("XDG_DATA_HOME");
    add(data.is_absolute() ? data : home / ".local" / "share", "fonts");
    add(home, ".fonts");
    const char* shared = SDL_getenv("XDG_DATA_DIRS");
    std::string_view rest = shared && *shared ? shared : "/usr/local/share:/usr/share";
    while (!rest.empty())
    {
        std::string_view base = rest.substr(0, rest.find(':'));
        add(std::filesystem::path(base), "fonts");
        rest.remove_prefix(std::min(rest.size(), base.size() + 1));
    }
#endif
    return folders;
}

std::vector<std::string> interfaceFonts()
{
#if defined(_WIN32)
    NONCLIENTMETRICSW metrics = {};
    metrics.cbSize = sizeof(metrics);
    std::vector<std::string> names;
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0))
    {
        names.push_back(pathText(std::filesystem::path(metrics.lfMessageFont.lfFaceName)));
    }
    names.push_back("Segoe UI");
    return names;
#else
    return {"Adwaita Sans", "Cantarell", "Ubuntu Sans", "Ubuntu", "Noto Sans", "DejaVu Sans"};
#endif
}

std::filesystem::path stateFolder()
{
#if defined(_WIN32)
    std::filesystem::path base = pathVariable("LOCALAPPDATA");
#else
    std::filesystem::path base = pathVariable("XDG_STATE_HOME");
    if (!base.is_absolute()) // as above
    {
        base = pathVariable("HOME");
        base = base.empty() ? base : base / ".local" / "state";
    }
#endif
    return base.empty() ? base : base / "osmium";
}

std::filesystem::path dataFolder()
{
#if defined(_WIN32)
    std::filesystem::path base = pathVariable("LOCALAPPDATA");
#else
    std::filesystem::path base = pathVariable("XDG_DATA_HOME");
    if (!base.is_absolute()) // as above
    {
        base = pathVariable("HOME");
        base = base.empty() ? base : base / ".local" / "share";
    }
#endif
    return base.empty() ? base : base / "osmium";
}

std::filesystem::path kdeConfigFolder()
{
#if defined(_WIN32)
    return {};
#else
    // A list, such as "KDE" or "ubuntu:GNOME". What's left of KDE's settings
    // is no use on another desktop.
    const char* desktops = SDL_getenv("XDG_CURRENT_DESKTOP");
    for (std::string_view rest = desktops ? desktops : ""; !rest.empty();)
    {
        std::string_view name = rest.substr(0, rest.find(':'));
        if (name == "KDE")
        {
            return configFolder().parent_path();
        }
        rest.remove_prefix(std::min(rest.size(), name.size() + 1));
    }
    return {};
#endif
}

std::string pathForPeople(const std::filesystem::path& path)
{
#if !defined(_WIN32)
    std::filesystem::path home = pathVariable("HOME");
    if (!home.empty() && path != home && isWithin(path, home))
    {
        return "~/" + pathText(path.lexically_relative(home));
    }
#endif
    return pathText(path);
}

Result<void> openPage(const std::string& address)
{
    if (!SDL_OpenURL(address.c_str()))
    {
        return fail(ErrorCode::Platform, std::format("couldn't open {}: {}", address, SDL_GetError()));
    }
    return {};
}

Result<void> setClipboardText(const std::string& text)
{
    if (!SDL_SetClipboardText(text.c_str()))
    {
        return fail(ErrorCode::Platform, std::format("couldn't copy to the clipboard: {}", SDL_GetError()));
    }
    return {};
}

std::string clipboardText()
{
    char* text = SDL_GetClipboardText(); // never null: "" when empty
    std::string result = text ? text : "";
    SDL_free(text);
    return result;
}

} // namespace osmium::platform
