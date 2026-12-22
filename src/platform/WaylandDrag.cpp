// How a drag goes, in Wayland's terms:
//
// 1. We make a *data source* (what's dragged) and attach the window to it,
//    then start the drag with the serial number of the button press. The
//    compositor takes the pointer: SDL gets no more of the mouse.
// 2. When the pointer comes over a window, its app gets a *data offer*
//    through its *data device*, and says whether it wants it. We take only
//    our own. Nothing is ever transferred, as we know what's dragged.
// 3. In the end the source hears that it was dropped, or cancelled.
//
// An error in the protocol ends the whole connection, SDL's too, so its
// rules are followed closely. An app can't cancel a drag either.

#include "platform/WaylandDrag.h"

#include "core/Log.h"

#include <SDL3/SDL.h>

#include <dlfcn.h>
#include <unistd.h>
#include <wayland-client-core.h>

#include <algorithm>
#include <cstdint>
#include <string_view>

// libwayland is loaded at run time, so its functions are called through
// these pointers. The generated code calls them by their own names, which
// the macros below lead here.
#define OSMIUM_WAYLAND_FUNCTIONS(DO)                                                                                   \
    DO(wl_proxy_marshal_flags)                                                                                         \
    DO(wl_proxy_add_listener)                                                                                          \
    DO(wl_proxy_destroy)                                                                                               \
    DO(wl_proxy_get_version)                                                                                           \
    DO(wl_proxy_get_user_data)                                                                                         \
    DO(wl_proxy_set_user_data)                                                                                         \
    DO(wl_proxy_create_wrapper)                                                                                        \
    DO(wl_proxy_wrapper_destroy)                                                                                       \
    DO(wl_proxy_set_queue)                                                                                             \
    DO(wl_display_create_queue)                                                                                        \
    DO(wl_event_queue_destroy)                                                                                         \
    DO(wl_display_dispatch_queue_pending)                                                                              \
    DO(wl_display_roundtrip_queue)                                                                                     \
    DO(wl_display_flush)

namespace {

struct WaylandFunctions
{
#define OSMIUM_DECLARE(name) decltype(&::name) name = nullptr;
    OSMIUM_WAYLAND_FUNCTIONS(OSMIUM_DECLARE)
#undef OSMIUM_DECLARE

    bool load(void* library)
    {
        bool all = true;
#define OSMIUM_LOAD(function)                                                                                          \
    function = reinterpret_cast<decltype(function)>(dlsym(library, #function));                                        \
    all = all && function;
        OSMIUM_WAYLAND_FUNCTIONS(OSMIUM_LOAD)
#undef OSMIUM_LOAD
        return all;
    }
};

WaylandFunctions libwayland;

} // namespace

#define wl_proxy_marshal_flags (*libwayland.wl_proxy_marshal_flags)
#define wl_proxy_add_listener (*libwayland.wl_proxy_add_listener)
#define wl_proxy_destroy (*libwayland.wl_proxy_destroy)
#define wl_proxy_get_version (*libwayland.wl_proxy_get_version)
#define wl_proxy_get_user_data (*libwayland.wl_proxy_get_user_data)
#define wl_proxy_set_user_data (*libwayland.wl_proxy_set_user_data)
#define wl_proxy_create_wrapper (*libwayland.wl_proxy_create_wrapper)
#define wl_proxy_wrapper_destroy (*libwayland.wl_proxy_wrapper_destroy)
#define wl_proxy_set_queue (*libwayland.wl_proxy_set_queue)
#define wl_display_create_queue (*libwayland.wl_display_create_queue)
#define wl_event_queue_destroy (*libwayland.wl_event_queue_destroy)
#define wl_display_dispatch_queue_pending (*libwayland.wl_display_dispatch_queue_pending)
#define wl_display_roundtrip_queue (*libwayland.wl_display_roundtrip_queue)
#define wl_display_flush (*libwayland.wl_display_flush)

// Generated from the protocols: the requests, and descriptions of the
// interfaces (cmake/WaylandProtocol.cmake).
#include "wayland-protocol.h"
#include "xdg-shell-protocol.h"
#include "xdg-toplevel-drag-v1-protocol.h"

#include "wayland-protocol.c"
#include "xdg-shell-protocol.c"
#include "xdg-toplevel-drag-v1-protocol.c"

namespace osmium::platform::wayland {

namespace {

// No other program knows this type, so none will take a tab.
constexpr const char* dragType = "application/x-osmium-tab";

struct Connection
{
    void* library = nullptr;
    wl_display* display = nullptr; // SDL's; null if this isn't running
    wl_event_queue* queue = nullptr;
    wl_display* wrapper = nullptr; // the display, but new objects made from it use our queue
    wl_registry* registry = nullptr;
    wl_seat* seat = nullptr;
    wl_pointer* pointer = nullptr;
    wl_data_device_manager* manager = nullptr;
    wl_data_device* device = nullptr;
    xdg_toplevel_drag_manager_v1* dragManager = nullptr;

    uint32_t press = 0; // the serial of the button press that's held

    // Our drag, until the compositor says it's over.
    wl_data_source* source = nullptr;
    xdg_toplevel_drag_v1* carrying = nullptr;
    SDL_WindowID child = 0;       // the carried window, while it has a parent: see setParent()
    wl_callback* check = nullptr; // see checkListener
    bool answered = false;        // the compositor has said something about it
    bool released = false;        // the button, rather than cancelled
    bool dropped = false;         // on a window of ours

    // What's over one of our windows now.
    wl_data_offer* offer = nullptr;
    uint32_t enterSerial = 0;
    int answersDue = 0; // see answerOffer()
    SDL_Window* over = nullptr; // null if it isn't ours

    std::deque<Event>* events = nullptr; // during dispatch()
};

Connection connection;

void report(EventType type, SDL_Window* window, wl_fixed_t x = 0, wl_fixed_t y = 0)
{
    if (!connection.events)
    {
        return;
    }
    Event event{type};
    if (window)
    {
        // Wayland's units are logical, ours are pixels.
        double density = static_cast<double>(SDL_GetWindowPixelDensity(window));
        event.window = SDL_GetWindowID(window);
        event.x = static_cast<float>(wl_fixed_to_double(x) * density);
        event.y = static_cast<float>(wl_fixed_to_double(y) * density);
    }
    connection.events->push_back(event);
}

template <class T>
T* handleOf(SDL_Window* window, const char* property)
{
    return static_cast<T*>(SDL_GetPointerProperty(SDL_GetWindowProperties(window), property, nullptr));
}

SDL_Window* windowOf(wl_surface* surface)
{
    int count = 0;
    SDL_Window** windows = SDL_GetWindows(&count);
    SDL_Window* found = nullptr;
    for (int i = 0; i < count; ++i)
    {
        if (surface && handleOf<wl_surface>(windows[i], SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER) == surface)
        {
            found = windows[i];
        }
    }
    SDL_free(windows);
    return found;
}

// --- The pointer: only for the serial of a press ----------------------------------

void pointerButton(void*, wl_pointer*, uint32_t serial, uint32_t, uint32_t, uint32_t state)
{
    connection.press = state == WL_POINTER_BUTTON_STATE_PRESSED ? serial : 0;
}

constexpr wl_pointer_listener pointerListener = {
    .enter = [](void*, wl_pointer*, uint32_t, wl_surface*, wl_fixed_t, wl_fixed_t) {},
    .leave = [](void*, wl_pointer*, uint32_t, wl_surface*) {},
    .motion = [](void*, wl_pointer*, uint32_t, wl_fixed_t, wl_fixed_t) {},
    .button = pointerButton,
    .axis = [](void*, wl_pointer*, uint32_t, uint32_t, wl_fixed_t) {},
    .frame = [](void*, wl_pointer*) {},
    .axis_source = [](void*, wl_pointer*, uint32_t) {},
    .axis_stop = [](void*, wl_pointer*, uint32_t, uint32_t) {},
    .axis_discrete = [](void*, wl_pointer*, uint32_t, int32_t) {},
    .axis_value120 = nullptr, // these come with later versions than we ask for
    .axis_relative_direction = nullptr,
};

void releasePointer()
{
    if (connection.pointer)
    {
        wl_pointer_get_version(connection.pointer) >= WL_POINTER_RELEASE_SINCE_VERSION
            ? wl_pointer_release(connection.pointer)
            : wl_pointer_destroy(connection.pointer);
        connection.pointer = nullptr;
    }
}

constexpr wl_seat_listener seatListener = {
    .capabilities =
        [](void*, wl_seat* seat, uint32_t capabilities) {
            // A mouse may be plugged in or taken out at any time.
            if (!(capabilities & WL_SEAT_CAPABILITY_POINTER))
            {
                releasePointer();
            }
            else if (!connection.pointer)
            {
                connection.pointer = wl_seat_get_pointer(seat);
                wl_pointer_add_listener(connection.pointer, &pointerListener, nullptr);
            }
        },
    .name = [](void*, wl_seat*, const char*) {},
};

// --- A drag over our windows --------------------------------------------------------

void forgetOffer()
{
    if (connection.offer)
    {
        wl_data_offer_destroy(connection.offer);
        connection.offer = nullptr;
    }
    connection.over = nullptr;
    connection.answersDue = 0;
}

// Says that we'd take what's over our window. SDL has a data device too, and
// is offered the same: it refuses anything but files and text. The compositor
// goes by the last answer, so ours has to come after SDL's. Usually SDL has
// had its turn when we get ours; but if something else read the connection in
// between (Vulkan does), we're first. So we answer twice: now, and after
// SDL's next turn.
void answerOffer()
{
    --connection.answersDue;
    wl_data_offer_accept(connection.offer, connection.enterSerial, dragType);
    if (wl_data_offer_get_version(connection.offer) >= WL_DATA_OFFER_SET_ACTIONS_SINCE_VERSION)
    {
        wl_data_offer_set_actions(connection.offer, WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE,
                                  WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE);
    }
}

void dragEntered(void*, wl_data_device*, uint32_t serial, wl_surface* surface, wl_fixed_t x, wl_fixed_t y,
                 wl_data_offer* offer)
{
    forgetOffer();
    connection.offer = offer;
    // Other programs' drags are for SDL to answer.
    if (offer && connection.source)
    {
        connection.over = windowOf(surface);
    }
    if (connection.over)
    {
        connection.enterSerial = serial;
        connection.answersDue = 2;
        report(EventType::DragMoved, connection.over, x, y);
    }
}

void dragMoved(void*, wl_data_device*, uint32_t, wl_fixed_t x, wl_fixed_t y)
{
    if (connection.over)
    {
        connection.answersDue = 2;
        report(EventType::DragMoved, connection.over, x, y);
    }
}

void dragLeft(void*, wl_data_device*)
{
    if (connection.over)
    {
        report(EventType::DragMoved, nullptr);
    }
    forgetOffer();
}

void dragDropped(void*, wl_data_device*)
{
    if (connection.over)
    {
        connection.dropped = true;
        report(EventType::DragDropped, connection.over);
        if (wl_data_offer_get_version(connection.offer) >= WL_DATA_OFFER_FINISH_SINCE_VERSION)
        {
            wl_data_offer_finish(connection.offer);
        }
    }
    forgetOffer();
}

constexpr wl_data_device_listener deviceListener = {
    .data_offer = [](void*, wl_data_device*, wl_data_offer*) {}, // comes again with one of the next two
    .enter = dragEntered,
    .leave = dragLeft,
    .motion = dragMoved,
    .drop = dragDropped,
    .selection =
        [](void*, wl_data_device*, wl_data_offer* offer) {
            if (offer)
            {
                wl_data_offer_destroy(offer); // the clipboard is SDL's
            }
        },
};

// --- Our own drag -------------------------------------------------------------------

// KWin raises whatever window the pointer is over: after a second's rest, and
// when the button is let go. Over another program's window, that one would end
// up covering the window the tab came from. But in the end KWin raises the
// carried window, and a window's parent is raised with it. So the one it came
// from is its parent for as long as the drag lasts. (Not with
// SDL_SetWindowParent(), as SDL destroys a window's children with it.)
void setParent(SDL_Window* carried, SDL_Window* from)
{
    if (carried == from)
    {
        return;
    }
    xdg_toplevel_set_parent(handleOf<xdg_toplevel>(carried, SDL_PROP_WINDOW_WAYLAND_XDG_TOPLEVEL_POINTER),
                            handleOf<xdg_toplevel>(from, SDL_PROP_WINDOW_WAYLAND_XDG_TOPLEVEL_POINTER));
    connection.child = SDL_GetWindowID(carried);
}

void clearParent()
{
    // The window may have been closed by now, or hidden.
    SDL_Window* window = SDL_GetWindowFromID(connection.child);
    connection.child = 0;
    if (!window)
    {
        return;
    }
    if (auto* toplevel = handleOf<xdg_toplevel>(window, SDL_PROP_WINDOW_WAYLAND_XDG_TOPLEVEL_POINTER))
    {
        xdg_toplevel_set_parent(toplevel, nullptr);
    }
}

void endCarrying()
{
    clearParent();
    if (connection.carrying)
    {
        xdg_toplevel_drag_v1_destroy(connection.carrying);
        connection.carrying = nullptr;
    }
}

void endDrag()
{
    endCarrying(); // has to go before the source does
    wl_data_source_destroy(connection.source);
    connection.source = nullptr;
    connection.press = 0; // the compositor kept the button's release to itself
}

constexpr wl_data_source_listener sourceListener = {
    .target = [](void*, wl_data_source*, const char*) { connection.answered = true; },
    .send = [](void*, wl_data_source*, const char*, int32_t file) { close(file); }, // nothing to send
    .cancelled =
        [](void*, wl_data_source*) {
            // At once, if the button was let go before it could begin.
            bool released = connection.released || !connection.answered;
            if (!connection.dropped)
            {
                report(released ? EventType::DragDropped : EventType::DragCancelled, nullptr);
            }
            endDrag();
        },
    .dnd_drop_performed =
        [](void*, wl_data_source*) {
            connection.released = true;
            endCarrying(); // allowed from here on, and the window stays where it is
        },
    .dnd_finished = [](void*, wl_data_source*) { endDrag(); },
    .action = [](void*, wl_data_source*, uint32_t) { connection.answered = true; },
};

// The compositor ignores a drag if the button was let go in the meantime,
// without saying so. But it answers everything in turn: so if nothing has
// come by the time of its answer to a later question, there's no drag.
constexpr wl_callback_listener checkListener = {
    .done =
        [](void*, wl_callback* callback, uint32_t) {
            wl_callback_destroy(callback);
            connection.check = nullptr;
            if (connection.source && !connection.answered)
            {
                report(EventType::DragDropped, nullptr);
                endDrag();
            }
        },
};

// --- Connecting ---------------------------------------------------------------------

void globalFound(void*, wl_registry* registry, uint32_t name, const char* interfaceName, uint32_t version)
{
    std::string_view interface = interfaceName;
    if (interface == "wl_seat" && !connection.seat)
    {
        // Not above version 5: pointerListener has just that one's events.
        connection.seat = static_cast<wl_seat*>(
            wl_registry_bind(registry, name, &osmium_wl_seat_interface, std::min<uint32_t>(version, 5)));
        wl_seat_add_listener(connection.seat, &seatListener, nullptr);
    }
    else if (interface == "wl_data_device_manager" && !connection.manager)
    {
        connection.manager = static_cast<wl_data_device_manager*>(
            wl_registry_bind(registry, name, &osmium_wl_data_device_manager_interface, std::min<uint32_t>(version, 3)));
    }
    else if (interface == "xdg_toplevel_drag_manager_v1" && !connection.dragManager)
    {
        connection.dragManager = static_cast<xdg_toplevel_drag_manager_v1*>(
            wl_registry_bind(registry, name, &osmium_xdg_toplevel_drag_manager_v1_interface, 1));
    }
}

constexpr wl_registry_listener registryListener = {
    .global = globalFound,
    .global_remove = [](void*, wl_registry*, uint32_t) {},
};

} // namespace

void start()
{
    if (std::string_view(SDL_GetCurrentVideoDriver()) != "wayland")
    {
        return;
    }
    void* library = dlopen("libwayland-client.so.0", RTLD_NOW | RTLD_LOCAL);
    if (!library || !libwayland.load(library))
    {
        logWarning("couldn't load libwayland-client: tabs can't be dragged between windows");
        return;
    }
    connection.library = library;
    connection.display = static_cast<wl_display*>(
        SDL_GetPointerProperty(SDL_GetGlobalProperties(), SDL_PROP_GLOBAL_VIDEO_WAYLAND_WL_DISPLAY_POINTER, nullptr));
    connection.queue = wl_display_create_queue(connection.display);
    connection.wrapper = static_cast<wl_display*>(wl_proxy_create_wrapper(connection.display));
    wl_proxy_set_queue(reinterpret_cast<wl_proxy*>(connection.wrapper), connection.queue);
    connection.registry = wl_display_get_registry(connection.wrapper);
    wl_registry_add_listener(connection.registry, &registryListener, nullptr);
    // The first brings what there is, the second whether the seat has a pointer.
    wl_display_roundtrip_queue(connection.display, connection.queue);
    wl_display_roundtrip_queue(connection.display, connection.queue);
    if (connection.seat && connection.manager)
    {
        connection.device = wl_data_device_manager_get_data_device(connection.manager, connection.seat);
        wl_data_device_add_listener(connection.device, &deviceListener, nullptr);
    }
}

void stop()
{
    if (!connection.display)
    {
        return;
    }
    forgetOffer();
    if (connection.check)
    {
        wl_callback_destroy(connection.check);
    }
    if (connection.source)
    {
        endDrag();
    }
    if (connection.device)
    {
        wl_data_device_get_version(connection.device) >= WL_DATA_DEVICE_RELEASE_SINCE_VERSION
            ? wl_data_device_release(connection.device)
            : wl_data_device_destroy(connection.device);
    }
    if (connection.dragManager)
    {
        xdg_toplevel_drag_manager_v1_destroy(connection.dragManager);
    }
    if (connection.manager)
    {
        wl_data_device_manager_destroy(connection.manager);
    }
    releasePointer();
    if (connection.seat)
    {
        wl_seat_get_version(connection.seat) >= WL_SEAT_RELEASE_SINCE_VERSION ? wl_seat_release(connection.seat)
                                                                              : wl_seat_destroy(connection.seat);
    }
    wl_registry_destroy(connection.registry);
    wl_proxy_wrapper_destroy(connection.wrapper);
    wl_display_flush(connection.display);
    wl_event_queue_destroy(connection.queue);
    dlclose(connection.library);
    connection = {};
}

bool canDrag()
{
    return connection.device && connection.dragManager;
}

bool isDragging()
{
    return connection.source != nullptr;
}

bool startDrag(SDL_Window* from, SDL_Window* carried, int x, int y)
{
    auto* toplevel = handleOf<xdg_toplevel>(carried, SDL_PROP_WINDOW_WAYLAND_XDG_TOPLEVEL_POINTER);
    if (!canDrag() || connection.source || !connection.press || !toplevel)
    {
        return false;
    }
    connection.answered = false;
    connection.released = false;
    connection.dropped = false;
    connection.source = wl_data_device_manager_create_data_source(connection.manager);
    wl_data_source_add_listener(connection.source, &sourceListener, nullptr);
    wl_data_source_offer(connection.source, dragType);
    if (wl_data_source_get_version(connection.source) >= WL_DATA_SOURCE_SET_ACTIONS_SINCE_VERSION)
    {
        wl_data_source_set_actions(connection.source, WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE);
    }
    connection.carrying = xdg_toplevel_drag_manager_v1_get_xdg_toplevel_drag(connection.dragManager, connection.source);
    xdg_toplevel_drag_v1_attach(connection.carrying, toplevel, x, y);
    setParent(carried, from);
    wl_data_device_start_drag(connection.device, connection.source,
                              handleOf<wl_surface>(from, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER), nullptr,
                              connection.press);
    if (!connection.check)
    {
        connection.check = wl_display_sync(connection.wrapper);
        wl_callback_add_listener(connection.check, &checkListener, nullptr);
    }
    wl_display_flush(connection.display);
    return true;
}

void dispatch(std::deque<Event>& events)
{
    if (!connection.display)
    {
        return;
    }
    connection.events = &events;
    wl_display_dispatch_queue_pending(connection.display, connection.queue);
    connection.events = nullptr;
    if (connection.answersDue > 0)
    {
        answerOffer();
        wl_display_flush(connection.display);
    }
}

} // namespace osmium::platform::wayland
