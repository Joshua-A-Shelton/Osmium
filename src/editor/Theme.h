#pragma once

// The colours everything is drawn in (spec §10.2). They're named by role,
// not by the part of the window that uses them, so a theme is short and the
// parts match.
//
// The app owns one Theme and the widgets refer to it: changing it and
// drawing again is all a switch takes.

#include "core/Json.h"
#include "editor/Language.h"
#include "render/Quad.h"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace osmium::editor {

struct Theme
{
    render::Color background; // behind the text
    render::Color panel;      // tabs, status line, text fields
    render::Color gutter;     // behind the line numbers
    render::Color popup;      // the command palette, quick open
    render::Color border;     // around popups; buttons under the pointer
    render::Color hover;      // tabs and rows under the pointer
    render::Color selection;  // selected text and rows
    render::Color match;      // what was found in the text
    render::Color text;
    render::Color mutedText; // inactive tabs, shortcuts, the status line
    render::Color faintText; // line numbers, hints
    render::Color accent;    // the active tab's mark, matched letters
    render::Color caret;
    render::Color error;
    render::Color warning;
    // Parts of a text (Language.h).
    render::Color comment;
    render::Color keyword;
    render::Color type;
    render::Color function;
    render::Color string;
    render::Color escape;
    render::Color number;
    render::Color directive;
    render::Color titleBar; // of a window with the keyboard's focus
    render::Color titleText;
    render::Color inactiveTitleBar; // of the others
    render::Color inactiveTitleText;

    render::Color of(TextKind kind) const;
};

Theme darkTheme();
Theme lightTheme();
// "dark" or "light"; nothing for any other name.
std::optional<Theme> builtInTheme(std::string_view name);

// The colours by the names theme files use, for reading and listing them.
struct ThemeColor
{
    std::string_view name;
    render::Color Theme::* color;
    std::string_view description;
};
std::span<const ThemeColor> themeColors();

// "#RRGGBB", or "#RRGGBBAA" with an opacity.
std::optional<render::Color> parseColor(std::string_view text);
std::string colorText(render::Color color);

// Reads a theme file:
//
//   { "base": "light", "accent": "#C2410C" }
//
// Colours it doesn't give are the base's ("dark" if there's none). Entries
// with a mistake are skipped, and each gives a message that starts with its
// line.
std::vector<std::string> readTheme(const Json& file, Theme& theme);

// What a new theme file starts out as: a built-in theme, with every colour
// listed but none changed.
std::string newThemeFile(std::string_view name, std::string_view base);
// The same for a theme of any colors: those that aren't the base's are given.
std::string newThemeFile(std::string_view name, std::string_view base, const Theme& colors);

} // namespace osmium::editor
