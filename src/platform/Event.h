#pragma once

// Input and window events, as plain data. On its own, so that code which
// only reacts to events (the ui module) needs neither SDL nor a window.

#include <cstdint>
#include <string>

namespace osmium::platform {

// A key, by what the keyboard layout says it is: on a German keyboard the
// key labelled Z is Key::Z, wherever it sits. Shortcuts use these. Typed
// text will arrive separately, as text events (dead keys, input methods
// and Shift turn key presses into text in ways a key code can't show).
enum class Key : uint16_t
{
    Unknown,
    A, B, C, D, E, F, G, H, I, J, K, L, M, N, O, P, Q, R, S, T, U, V, W, X, Y, Z,
    Digit0, Digit1, Digit2, Digit3, Digit4, Digit5, Digit6, Digit7, Digit8, Digit9,
    F1, F2, F3, F4, F5, F6, F7, F8, F9, F10, F11, F12,
    Escape, Enter, Tab, Backspace, Delete, Insert, Space,
    Left, Right, Up, Down, Home, End, PageUp, PageDown,
    Minus, Equals, LeftBracket, RightBracket, Semicolon, Apostrophe, Comma, Period, Slash, Backslash, Grave,
};

enum class MouseButton : uint8_t
{
    None,
    Left,
    Middle,
    Right,
};

// The modifier keys held during a key event.
struct Modifiers
{
    bool shift = false;
    bool ctrl = false;
    bool alt = false;
    bool super = false; // the Windows / Command key
    bool operator==(const Modifiers&) const = default;
};

// The events Osmium reacts to so far. SDL has many more; waitEvent() skips
// the ones that aren't listed here.
enum class EventType
{
    Quit,       // the app was asked to quit
    CloseRequested, // the user wants to close the window
    Resized,    // the drawable size in pixels changed
    Exposed,    // the window's contents were lost and must be drawn again
    Hidden, // can't be seen (Wayland, X11); Exposed when it can again
    Minimized,  // hidden: don't draw until Restored
    Restored,   // shown again, or back from being maximized
    Maximized,
    KeyDown,    // key, modifiers, repeat
    KeyUp,      // key, modifiers
    MouseMoved, // x, y
    MouseLeft,  // the pointer left the window
    Wheel,      // wheelX, wheelY
    SystemThemeChanged,  // systemPrefersDark() may have changed
    DisplayScaleChanged, // Window::displayScale() changed (moved to another display)
    TasksPosted, // call runPostedTasks()
    TextInput,   // text: typed text, UTF-8 (after the keyboard layout, dead keys and input methods)
    MouseDown,   // button, clicks, x, y, modifiers
    MouseUp,     // button, x, y, modifiers
    FocusGained, // the window now receives keyboard input
    FocusLost,
    // While a window is dragged (startWindowDrag), instead of mouse events:
    DragMoved,     // x, y; the window it's over, never the dragged one. 0 if it's over none of ours
    DragDropped,   // the button was released, over the window of the last DragMoved
    DragCancelled, // it's over, by Escape
};

struct Event
{
    EventType type;
    uint32_t window = 0; // the window it's for (Window::id()); 0 if it's for the whole app
    Key key = Key::Unknown;
    Modifiers modifiers; // key, wheel and mouse events
    bool repeat = false; // KeyDown sent again because the key is held
    // The pointer, in physical pixels from the window's top-left (the same
    // units as PixelSize and the renderer's coordinates).
    float x = 0.0f;
    float y = 0.0f;
    // Wheel: how far to scroll, in wheel steps ("notches"); touchpads give
    // fractions. Positive y scrolls the content down, towards the end;
    // positive x scrolls it to the right. (So the user's own "natural
    // scrolling" setting is already applied.)
    float wheelX = 0.0f;
    float wheelY = 0.0f;
    MouseButton button = MouseButton::None;
    uint8_t clicks = 0; // MouseDown: 1 for a single click, 2 for a double click, and so on
    std::string text;   // TextInput
};

// The mouse pointer's look while it's over the window.
enum class PointerShape
{
    Arrow,
    Text,           // an I-beam, over editable text
    Hand,           // over a link
    ResizeSideways, // arrows, over an upright divider
    ResizeUpDown,
};

} // namespace osmium::platform
