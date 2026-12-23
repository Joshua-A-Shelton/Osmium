#pragma once

// A theme made of the desktop's own colors (spec §10.5). KDE keeps its color
// scheme in the file "kdeglobals", in the user's configuration folder: a
// group of colors for each kind of surface.

#include "editor/Theme.h"

#include <optional>
#include <string_view>

namespace osmium::editor {

// From the contents of kdeglobals. Nothing if there's no color scheme in it.
//
// Themes have fewer text colors than KDE: the same text color is used on the
// text's background, on panels, and on selections. So where the scheme's
// colors wouldn't be readable together, they're moved closer to ones that
// are. What KDE has no color for (what was found, say) is mixed from others.
std::optional<Theme> readColorScheme(std::string_view kdeglobals);

} // namespace osmium::editor
