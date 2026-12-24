#include "editor/DesktopTheme.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <initializer_list>

namespace osmium::editor {

namespace {

using render::Color;

std::string_view trimmed(std::string_view text)
{
    size_t start = text.find_first_not_of(" \t\r");
    return start == std::string_view::npos ? std::string_view()
                                           : text.substr(start, text.find_last_not_of(" \t\r") - start + 1);
}

// "255,122,34", perhaps with an opacity as a fourth number (not used), or
// "#FF7A22".
std::optional<Color> readColor(std::string_view text)
{
    if (text.starts_with('#'))
    {
        return parseColor(text);
    }
    std::array<int, 3> channels = {};
    for (int& channel : channels)
    {
        std::string_view number = trimmed(text.substr(0, text.find(',')));
        const char* end = number.data() + number.size();
        std::from_chars_result read = std::from_chars(number.data(), end, channel);
        if (read.ec != std::errc() || read.ptr != end || channel < 0 || channel > 255)
        {
            return std::nullopt;
        }
        text.remove_prefix(std::min(text.size(), text.find(',')));
        text.remove_prefix(text.empty() ? 0 : 1);
    }
    auto unit = [](int channel) { return static_cast<float>(channel) / 255.0f; };
    return Color{unit(channels[0]), unit(channels[1]), unit(channels[2]), 1.0f};
}

// A color of the scheme, such as "BackgroundNormal" in the group
// "[Colors:View]". It's called a few dozen times on a file of a few kB, when
// the scheme changes, so it simply looks through it.
std::optional<Color> find(std::string_view file, std::string_view group, std::string_view key)
{
    bool inGroup = false;
    while (!file.empty())
    {
        std::string_view line = file.substr(0, file.find('\n'));
        file.remove_prefix(std::min(file.size(), line.size() + 1));
        line = trimmed(line);
        if (line.starts_with('['))
        {
            inGroup = line == group;
        }
        else if (size_t equals = line.find('='); inGroup && equals != std::string_view::npos)
        {
            // A key may be followed by options, as in "key[$i]".
            std::string_view name = trimmed(line.substr(0, std::min(equals, line.find('['))));
            if (name == key)
            {
                return readColor(trimmed(line.substr(equals + 1)));
            }
        }
    }
    return std::nullopt;
}

// `amount` 0 gives a, and 1 gives b.
Color mix(Color a, Color b, float amount)
{
    auto between = [amount](float x, float y) { return x + (y - x) * amount; };
    return {between(a.r, b.r), between(a.g, b.g), between(a.b, b.b), 1.0f};
}

// How far apart two colors are for reading, from 1 to 21 (WCAG 2).
float contrast(Color a, Color b)
{
    auto luminance = [](Color c) {
        auto linear = [](float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); };
        return 0.2126f * linear(c.r) + 0.7152f * linear(c.g) + 0.0722f * linear(c.b);
    };
    float x = luminance(a);
    float y = luminance(b);
    return (std::max(x, y) + 0.05f) / (std::min(x, y) + 0.05f);
}

// `color`, or if it isn't readable on all of the backgrounds, the nearest on
// the way to `text` that is.
Color readable(Color color, Color text, std::initializer_list<Color> backgrounds, float least)
{
    for (int step = 0; step < 10; ++step)
    {
        Color candidate = mix(color, text, static_cast<float>(step) / 10.0f);
        if (std::ranges::all_of(backgrounds, [&](Color back) { return contrast(candidate, back) >= least; }))
        {
            return candidate;
        }
    }
    return text;
}

// `background` with as much of `color` as leaves the text on it readable, up
// to `most`.
Color tinted(Color background, Color color, float most, std::initializer_list<Color> texts, float least)
{
    for (float amount = most; amount > 0.1f; amount -= 0.05f)
    {
        Color candidate = mix(background, color, amount);
        if (std::ranges::all_of(texts, [&](Color text) { return contrast(text, candidate) >= least; }))
        {
            return candidate;
        }
    }
    return mix(background, color, 0.1f);
}

} // namespace

std::optional<Theme> readColorScheme(std::string_view kdeglobals)
{
    auto view = [&](std::string_view key) { return find(kdeglobals, "[Colors:View]", key); };
    std::optional<Color> background = view("BackgroundNormal");
    std::optional<Color> text = view("ForegroundNormal");
    if (!background || !text || contrast(*background, *text) < 3.0f)
    {
        return std::nullopt;
    }
    Theme theme;
    theme.background = *background;
    theme.text = *text;

    // Some schemes have dark windows with light text fields, or the other way
    // around. The text's color doesn't work on both.
    Color window = find(kdeglobals, "[Colors:Window]", "BackgroundNormal").value_or(*background);
    theme.panel = contrast(window, *text) >= 4.5f ? window : mix(*background, *text, 0.06f);
    Color alternate = view("BackgroundAlternate").value_or(*background);
    theme.gutter = contrast(alternate, *text) >= 4.5f ? alternate : *background;
    theme.popup = mix(theme.panel, *text, 0.05f);
    theme.hover = mix(theme.panel, *text, 0.1f);
    theme.border = mix(theme.panel, *text, 0.2f); // KDE's frames are the same

    theme.mutedText = readable(view("ForegroundInactive").value_or(mix(*background, *text, 0.65f)), *text,
                               {theme.background, theme.panel, theme.popup, theme.hover}, 4.0f);
    theme.faintText = readable(mix(*background, theme.mutedText, 0.6f), *text,
                               {theme.background, theme.panel, theme.gutter, theme.popup}, 3.0f);
    theme.accent = readable(view("DecorationFocus").value_or(*text), *text,
                            {theme.background, theme.panel, theme.popup}, 4.0f);
    theme.error = readable(view("ForegroundNegative").value_or(theme.accent), *text,
                           {theme.background, theme.panel, theme.popup}, 4.0f);
    theme.caret = *text;

    // Schemes have no colors for code: they're those of our own theme that's
    // most like it, as far as they can be read on this background.
    bool isDark = contrast(*background, {0, 0, 0, 1}) < contrast(*background, {1, 1, 1, 1});
    const Theme own = isDark ? darkTheme() : lightTheme();
    theme.warning = readable(view("ForegroundNeutral").value_or(own.warning), *text,
                             {theme.background, theme.panel, theme.popup}, 4.0f);
    for (Color Theme::* part : {&Theme::comment, &Theme::keyword, &Theme::type, &Theme::function, &Theme::string,
                               &Theme::escape, &Theme::number, &Theme::directive})
    {
        theme.*part = readable(own.*part, *text, {theme.background}, 4.5f);
    }

    // KDE's selections are strong, with a text color of their own. Here the
    // text keeps its color, so they're toned down.
    Color selection = find(kdeglobals, "[Colors:Selection]", "BackgroundNormal").value_or(theme.accent);
    theme.selection = tinted(*background, selection, 0.6f, {*text, theme.mutedText}, 4.0f);
    theme.match = tinted(*background, view("ForegroundNeutral").value_or(theme.accent), 0.35f, {*text}, 5.0f);

    // The title bar has a text color of its own, so it may be different.
    auto titleBar = [&](std::string_view backKey, std::string_view textKey, Color usualText, Color& back,
                        Color& front) {
        std::optional<Color> schemeBack = find(kdeglobals, "[WM]", backKey);
        std::optional<Color> schemeText = find(kdeglobals, "[WM]", textKey);
        bool both = schemeBack && schemeText;
        back = both ? *schemeBack : theme.panel;
        front = both ? *schemeText : usualText;
    };
    titleBar("activeBackground", "activeForeground", theme.text, theme.titleBar, theme.titleText);
    titleBar("inactiveBackground", "inactiveForeground", theme.mutedText, theme.inactiveTitleBar,
             theme.inactiveTitleText);
    return theme;
}

} // namespace osmium::editor
