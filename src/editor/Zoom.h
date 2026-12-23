#pragma once

// How much larger or smaller than the settings say everything is shown (spec
// §10.2), the same in all windows. Not a setting: it's changed by commands
// and the wheel, and SessionStore remembers it.

#include "editor/Settings.h"

#include <optional>
#include <string_view>

namespace osmium::editor {

struct Zoom
{
    // In percent. The text of files has both.
    int everything = 100;
    int text = 100;
    bool operator==(const Zoom&) const = default;
};

constexpr int smallestZoom = 50;
constexpr int largestZoom = 300;

// After "zoom.in", "zoom.out", "zoom.textIn", "zoom.textOut" or "zoom.reset";
// nothing for any other command.
std::optional<Zoom> zoomAfter(std::string_view command, Zoom zoom);

// What to multiply the display's scale by, for all widgets.
float zoomScale(const Zoom& zoom);
// The font size of files' text, in the logical pixels of a display with that
// scale. However the settings and the zoom add up, it stays one that can be
// drawn.
float textSize(const Settings& settings, const Zoom& zoom);

} // namespace osmium::editor
