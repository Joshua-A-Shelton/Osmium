#pragma once

// The platform layer (spec §6.3): Osmium's only contact with SDL3. Other
// modules use these types and never include SDL headers, so SDL could be
// replaced here without touching them.

#include "core/Error.h"
#include "platform/Event.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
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
    friend struct WindowAccess; // dialogs and message boxes need the SDL window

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
    // How many pixels one logical unit is on the window's display (1 on a
    // standard display, 2 on a typical high-DPI one; may be fractional).
    // Sizes chosen by people, such as the font size, are multiplied by it.
    float displayScale() const;
    // The time between two refreshes of the window's display; zero if the
    // system doesn't say.
    std::chrono::nanoseconds refreshInterval() const;
    void setTitle(const std::string& title);

    // --- The title bar ---
    // Whether the app draws the title bar itself: then the system draws
    // none, nor a border, and the window can be resized by its edges, from
    // a few pixels inside.
    void setOwnTitleBar(bool own);
    // For a title bar of the app's own: says whether a point (in physical
    // pixels) is in the part that moves the window. The system handles
    // clicks there, so they don't arrive as events, except these: a double
    // click (as one MouseDown with 2 clicks) and the right button.
    void setMoveArea(std::function<bool(float x, float y)> contains);
    void minimize();
    void toggleMaximized();
    bool isMaximized() const;
    // The system's menu for the window (move, resize, close, ...), with its
    // corner at this point.
    void showSystemMenu(float x, float y);

    // Typed text arrives as TextInput events once this is called (input
    // methods and dead keys need it switched on).
    void startTextInput();
    // Where the caret is, in physical pixels, so an input method's popup
    // (for composing CJK text, say) can appear next to it.
    void setTextInputArea(float x, float y, float width, float height);

private:
    explicit Window(SDL_Window* sdlWindow);
    void destroy();

    SDL_Window* window = nullptr;
    struct TitleBarState;
    std::unique_ptr<TitleBarState> titleBar; // SDL calls back with it, so it stays in one place
    friend struct TitleBarEvents;
};

// Sleeps until an event arrives and returns it. This is what makes an idle
// editor use no CPU: the main thread blocks here between events.
Event waitEvent();

// As waitEvent, but gives up after `timeout`, returning nothing. For
// timers, such as the caret's blink.
std::optional<Event> waitEventFor(std::chrono::milliseconds timeout);

// Returns the next pending event without sleeping, or nothing if none is
// waiting. Used to drain a burst of events before drawing once.
std::optional<Event> pollEvent();

// Sleeps until `time`, to well within a millisecond (an ordinary sleep can
// be a few late).
void sleepUntil(std::chrono::steady_clock::time_point time);

// Changes the mouse pointer's look while it's over the window.
void setPointerShape(PointerShape shape);

// Whether the desktop is set to dark. True if it doesn't say.
bool systemPrefersDark();

// The folder for the user's own Osmium files (settings, shortcuts), such as
// ~/.config/osmium. It may not exist yet. Empty if the system doesn't say.
std::filesystem::path configFolder();

// The system clipboard, as UTF-8 text.
Result<void> setClipboardText(const std::string& text);
std::string clipboardText(); // empty if there's no text on it

// Queues `task` to run on the main thread, and wakes it with a
// TasksPosted event. Callable from any thread: this is how workers hand
// results back (spec §6.2).
void postToMainThread(std::function<void()> task);
// Runs the tasks posted so far. Main thread only, on TasksPosted.
void runPostedTasks();

// Shows the system's dialog for opening a file. It doesn't block: onDone
// runs later on the main thread (as a posted task) with the chosen path,
// or nothing if the dialog was cancelled or failed.
void showOpenFileDialog(const Window& parent, std::function<void(std::optional<std::filesystem::path>)> onDone);

// The same for saving: `suggested` is where the dialog starts (and the
// name it offers).
void showSaveFileDialog(const Window& parent, const std::filesystem::path& suggested,
                        std::function<void(std::optional<std::filesystem::path>)> onDone);

// Asks a question in a system message box, and blocks until it's answered
// (main thread only). Buttons are laid out left to right; Enter picks
// `defaultButton`, and Escape or closing the box picks `cancelButton`.
// Returns the index of the button chosen.
size_t showMessageBox(const Window& parent, const std::string& title, const std::string& message,
                      std::span<const std::string> buttons, size_t defaultButton, size_t cancelButton);

} // namespace osmium::platform
