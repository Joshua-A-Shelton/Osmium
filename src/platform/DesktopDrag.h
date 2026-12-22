#pragma once

// Dragging a window onto others on Windows and X11 (spec §10.5). An app can
// ask those where the pointer is on the desktop and move its own windows, so
// all it takes is to look every few milliseconds. (WaylandDrag.h is for where
// that isn't possible.) Only Platform.cpp uses it.

#include "platform/Event.h"

#include <deque>

struct SDL_Window;

namespace osmium::platform::desktop {

// While the left button is held: keeps the pointer at this place in
// `carried` (in SDL's units).
bool startDrag(SDL_Window* carried, int x, int y);
bool isDragging();
// Moves the window along, and adds what happened to `events`.
void update(std::deque<Event>& events);
void cancel(std::deque<Event>& events);

// The user went to this window. X11 doesn't say which of ours is on top, so
// the one used last is taken to be.
void windowUsed(uint32_t window);

} // namespace osmium::platform::desktop
