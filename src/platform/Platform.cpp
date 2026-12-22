#include "platform/Platform.h"

#include <SDL3/SDL.h>

#include "core/Log.h"

#include <algorithm>
#include <format>
#include <mutex>
#include <string_view>
#include <vector>

namespace osmium::platform {

namespace {

// The SDL event type that wakes the main thread for posted tasks.
uint32_t tasksPostedEvent = 0;

std::mutex postedMutex;
std::vector<std::function<void()>> postedTasks;
bool wakePending = false; // a TasksPosted event is queued and not yet handled

} // namespace

Result<void> initialize()
{
    // A kill signal (SIGTERM, or Ctrl+C in the terminal) ends Osmium at once.
    // By default SDL turns it into a quit event, and the unsaved-changes
    // question that brings up would leave the process waiting for an answer.
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    // Closing the last window already sends a close request. By default SDL
    // adds a quit event, which would ask about unsaved changes twice.
    SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, "0");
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

void Window::setTitle(const std::string& title)
{
    SDL_SetWindowTitle(window, title.c_str());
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

float Window::displayScale() const
{
    float scale = SDL_GetWindowDisplayScale(window);
    return scale > 0.0f ? scale : 1.0f;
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
    case SDLK_MINUS: return Key::Minus;
    case SDLK_EQUALS: return Key::Equals;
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

std::optional<Event> translate(const SDL_Event& event)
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
        if (event.type == tasksPostedEvent && tasksPostedEvent != 0)
        {
            return Event{EventType::TasksPosted};
        }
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

std::optional<Event> waitEventFor(std::chrono::milliseconds timeout)
{
    auto deadline = std::chrono::steady_clock::now() + timeout;
    while (true)
    {
        auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
        SDL_Event event;
        // Rounded up, so a wait never ends a little early and spins.
        if (!SDL_WaitEventTimeout(&event, static_cast<Sint32>(std::max<int64_t>(0, left.count() + 1))))
        {
            return std::nullopt; // timed out
        }
        if (std::optional<Event> translated = translate(event))
        {
            return translated;
        }
        if (std::chrono::steady_clock::now() >= deadline)
        {
            return std::nullopt;
        }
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
    return std::nullopt;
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
    static SDL_Cursor* sideways = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_EW_RESIZE);
    static SDL_Cursor* upDown = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_NS_RESIZE);
    SDL_Cursor* cursor = arrow;
    switch (shape)
    {
    case PointerShape::Arrow: break;
    case PointerShape::Text: cursor = text; break;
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

std::filesystem::path configFolder()
{
    // SDL's getenv gives UTF-8 everywhere.
    auto variable = [](const char* name) {
        const char* value = SDL_getenv(name);
        return std::filesystem::path(reinterpret_cast<const char8_t*>(value ? value : ""));
    };
#if defined(_WIN32)
    std::filesystem::path base = variable("APPDATA");
#else
    std::filesystem::path base = variable("XDG_CONFIG_HOME");
    if (!base.is_absolute()) // the standard says to ignore it then
    {
        base = variable("HOME");
        base = base.empty() ? base : base / ".config";
    }
#endif
    return base.empty() ? base : base / "osmium";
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
