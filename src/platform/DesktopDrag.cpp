#include "platform/DesktopDrag.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <vector>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <dwmapi.h>
#endif

namespace osmium::platform::desktop {

namespace {

struct Carrying
{
    SDL_WindowID window = 0; // 0 for none
    int grabX = 0;
    int grabY = 0;
    bool moved = false; // at least once, so (x, y) is known
    float x = 0;        // the pointer, on the desktop
    float y = 0;
    SDL_WindowID over = 0;
};

Carrying carrying;
std::vector<SDL_WindowID> recent; // the window used last comes first

#if defined(_WIN32)

HWND handleOf(SDL_Window* window)
{
    return static_cast<HWND>(
        SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
}

// Our window at this point, unless another program's covers it there.
SDL_Window* windowAt(float x, float y)
{
    HWND carried = handleOf(SDL_GetWindowFromID(carrying.window));
    POINT point = {static_cast<LONG>(x), static_cast<LONG>(y)};
    for (HWND handle = GetTopWindow(nullptr); handle; handle = GetWindow(handle, GW_HWNDNEXT))
    {
        RECT area = {};
        // "Cloaked": some that count as visible aren't shown.
        DWORD cloaked = 0;
        DwmGetWindowAttribute(handle, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
        bool clicksGoThrough = (GetWindowLongPtrW(handle, GWL_EXSTYLE) & WS_EX_TRANSPARENT) != 0;
        if (handle == carried || !IsWindowVisible(handle) || IsIconic(handle) || cloaked || clicksGoThrough ||
            !GetWindowRect(handle, &area) || !PtInRect(&area, point))
        {
            continue;
        }
        for (SDL_WindowID id : recent)
        {
            SDL_Window* window = SDL_GetWindowFromID(id);
            if (window && handleOf(window) == handle)
            {
                return window;
            }
        }
        return nullptr;
    }
    return nullptr;
}

#else

SDL_Window* windowAt(float x, float y)
{
    SDL_Point point = {static_cast<int>(x), static_cast<int>(y)};
    for (SDL_WindowID id : recent)
    {
        SDL_Window* window = SDL_GetWindowFromID(id);
        if (!window || id == carrying.window || (SDL_GetWindowFlags(window) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN)))
        {
            continue;
        }
        SDL_Rect area = {};
        SDL_GetWindowPosition(window, &area.x, &area.y);
        SDL_GetWindowSize(window, &area.w, &area.h);
        if (SDL_PointInRect(&point, &area))
        {
            return window;
        }
    }
    return nullptr;
}

#endif

} // namespace

bool startDrag(SDL_Window* carried, int x, int y)
{
    if (isDragging())
    {
        return false;
    }
    carrying = {.window = SDL_GetWindowID(carried), .grabX = x, .grabY = y};
    return true;
}

bool isDragging()
{
    return carrying.window != 0;
}

void update(std::deque<Event>& events)
{
    if (!isDragging())
    {
        return;
    }
    SDL_Window* carried = SDL_GetWindowFromID(carrying.window);
    if (!carried)
    {
        cancel(events); // closed meanwhile
        return;
    }
    float x = 0;
    float y = 0;
    SDL_MouseButtonFlags buttons = SDL_GetGlobalMouseState(&x, &y);
    if (!carrying.moved || x != carrying.x || y != carrying.y)
    {
        carrying.moved = true;
        carrying.x = x;
        carrying.y = y;
        SDL_SetWindowPosition(carried, static_cast<int>(x) - carrying.grabX, static_cast<int>(y) - carrying.grabY);
        Event event{EventType::DragMoved};
        if (SDL_Window* over = windowAt(x, y))
        {
            int left = 0;
            int top = 0;
            SDL_GetWindowPosition(over, &left, &top);
            float density = SDL_GetWindowPixelDensity(over);
            event.window = SDL_GetWindowID(over);
            event.x = (x - static_cast<float>(left)) * density;
            event.y = (y - static_cast<float>(top)) * density;
        }
        carrying.over = event.window;
        events.push_back(event);
    }
    if (!(buttons & SDL_BUTTON_LMASK))
    {
        Event event{EventType::DragDropped};
        event.window = carrying.over;
        events.push_back(event);
        carrying = {};
    }
}

void cancel(std::deque<Event>& events)
{
    if (isDragging())
    {
        carrying = {};
        events.push_back(Event{EventType::DragCancelled});
    }
}

void windowUsed(uint32_t window)
{
    std::erase_if(recent, [&](SDL_WindowID id) { return id == window || !SDL_GetWindowFromID(id); });
    recent.insert(recent.begin(), window);
}

} // namespace osmium::platform::desktop
