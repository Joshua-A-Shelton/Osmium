#pragma once

// Dragging a window onto others on Wayland (spec §10.5). An app there isn't
// told where its windows are or what's under the pointer outside them, so
// the compositor does it: a system drag-and-drop, with the
// xdg-toplevel-drag protocol, which carries a window along.
//
// SDL can't start one. So this talks to the compositor itself, over SDL's
// connection but with an event queue of its own. Only Platform.cpp uses it.

#include "platform/Event.h"

#include <deque>

struct SDL_Window;

namespace osmium::platform::wayland {

// After SDL has started, and before it stops. start() does nothing if SDL
// isn't using Wayland.
void start();
void stop();

// Whether the compositor can carry a window.
bool canDrag();
// From a press in `from` that's still held: carries `carried`, with the
// pointer at this place in it (in logical units). If it's a new window, it
// mustn't have been drawn yet.
bool startDrag(SDL_Window* from, SDL_Window* carried, int x, int y);
bool isDragging();

// Handles what has arrived, and adds drag events to `events`. To be called
// each time SDL has handled its own events.
void dispatch(std::deque<Event>& events);

} // namespace osmium::platform::wayland
