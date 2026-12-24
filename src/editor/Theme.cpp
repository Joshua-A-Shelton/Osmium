#include "editor/Theme.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <format>

namespace osmium::editor {

namespace {

constexpr render::Color hex(uint32_t rgb)
{
    return {static_cast<float>(rgb >> 16 & 0xFF) / 255.0f, static_cast<float>(rgb >> 8 & 0xFF) / 255.0f,
            static_cast<float>(rgb & 0xFF) / 255.0f, 1.0f};
}

constexpr ThemeColor colorList[] = {
    {"background", &Theme::background, "behind the text"},
    {"panel", &Theme::panel, "tabs, status line, text fields"},
    {"gutter", &Theme::gutter, "behind the line numbers"},
    {"popup", &Theme::popup, "the command palette and quick open"},
    {"border", &Theme::border, "around popups; buttons under the pointer"},
    {"hover", &Theme::hover, "tabs and rows under the pointer"},
    {"selection", &Theme::selection, "selected text and rows"},
    {"match", &Theme::match, "what was found in the text"},
    {"text", &Theme::text, "text"},
    {"mutedText", &Theme::mutedText, "inactive tabs, shortcuts, the status line"},
    {"faintText", &Theme::faintText, "line numbers, hints"},
    {"accent", &Theme::accent, "the active tab's mark, matched letters"},
    {"caret", &Theme::caret, "the caret"},
    {"error", &Theme::error, "error messages, and what's under errors in a file"},
    {"warning", &Theme::warning, "the same for warnings"},
    {"comment", &Theme::comment, "comments, in a file"},
    {"keyword", &Theme::keyword, "words of the language"},
    {"type", &Theme::type, "its own types"},
    {"function", &Theme::function, "functions"},
    {"string", &Theme::string, "text in quotes"},
    {"escape", &Theme::escape, "\\n and the like in it"},
    {"number", &Theme::number, "numbers"},
    {"directive", &Theme::directive, "#include and the like"},
    {"titleBar", &Theme::titleBar, "the title bar"},
    {"titleText", &Theme::titleText, "the menu and title in it"},
    {"inactiveTitleBar", &Theme::inactiveTitleBar, "the same, while another window is in use"},
    {"inactiveTitleText", &Theme::inactiveTitleText, ""},
};

} // namespace

Theme darkTheme()
{
    return {
        .background = hex(0x1E1F26),
        .panel = hex(0x16171C),
        .gutter = hex(0x191A20),
        .popup = hex(0x22242C),
        .border = hex(0x3A3D4C),
        .hover = hex(0x2A2D37),
        .selection = hex(0x2E3A56),
        .match = hex(0x4A4128),
        .text = hex(0xD8DAE0),
        .mutedText = hex(0x9A9EB0),
        .faintText = hex(0x6C7086),
        .accent = hex(0x7AA2F7),
        .caret = hex(0xE8EAF0),
        .error = hex(0xF06A6A),
        .warning = hex(0xE8B04A),
        .comment = hex(0x8A90A8),
        .keyword = hex(0xBB9AF7),
        .type = hex(0x4FC1C9),
        .function = hex(0x82AAFF),
        .string = hex(0x9ECE6A),
        .escape = hex(0xE0AF68),
        .number = hex(0xF5976C),
        .directive = hex(0xE288B8),
        .titleBar = hex(0x16171C),
        .titleText = hex(0xD8DAE0),
        .inactiveTitleBar = hex(0x16171C),
        .inactiveTitleText = hex(0x9A9EB0),
    };
}

Theme lightTheme()
{
    return {
        .background = hex(0xFBFBFC),
        .panel = hex(0xE8E9EE),
        .gutter = hex(0xF2F3F6),
        .popup = hex(0xF5F6F9),
        .border = hex(0xC4C8D4),
        .hover = hex(0xDCDFE8),
        .selection = hex(0xC6D8FA),
        .match = hex(0xF7E3A1),
        .text = hex(0x24262E),
        .mutedText = hex(0x565A6B),
        .faintText = hex(0x7E8394),
        .accent = hex(0x2459C4),
        .caret = hex(0x16171C),
        .error = hex(0xB42323),
        .warning = hex(0x8A5200),
        .comment = hex(0x5F6678),
        .keyword = hex(0x7A35B8),
        .type = hex(0x0B6E78),
        .function = hex(0x1F57B8),
        .string = hex(0x37701B),
        .escape = hex(0x8F5A00),
        .number = hex(0xA8470C),
        .directive = hex(0xA32F72),
        .titleBar = hex(0xE8E9EE),
        .titleText = hex(0x24262E),
        .inactiveTitleBar = hex(0xE8E9EE),
        .inactiveTitleText = hex(0x565A6B),
    };
}

render::Color Theme::of(TextKind kind) const
{
    switch (kind)
    {
    case TextKind::Plain: return text;
    case TextKind::Comment: return comment;
    case TextKind::Keyword: return keyword;
    case TextKind::Type: return type;
    case TextKind::Function: return function;
    case TextKind::String: return string;
    case TextKind::Escape: return escape;
    case TextKind::Number: return number;
    case TextKind::Directive: return directive;
    }
    return text;
}

std::optional<Theme> builtInTheme(std::string_view name)
{
    return name == "dark" ? std::optional(darkTheme()) : name == "light" ? std::optional(lightTheme()) : std::nullopt;
}

std::span<const ThemeColor> themeColors()
{
    return colorList;
}

std::optional<render::Color> parseColor(std::string_view text)
{
    if (!text.starts_with('#') || (text.size() != 7 && text.size() != 9))
    {
        return std::nullopt;
    }
    uint32_t value = 0;
    const char* end = text.data() + text.size();
    if (std::from_chars(text.data() + 1, end, value, 16).ptr != end)
    {
        return std::nullopt;
    }
    if (text.size() == 7)
    {
        return hex(value);
    }
    render::Color color = hex(value >> 8);
    color.a = static_cast<float>(value & 0xFF) / 255.0f;
    return color;
}

std::string colorText(render::Color color)
{
    auto byte = [](float channel) { return static_cast<int>(std::lround(std::clamp(channel, 0.0f, 1.0f) * 255.0f)); };
    std::string text = std::format("#{:02X}{:02X}{:02X}", byte(color.r), byte(color.g), byte(color.b));
    return byte(color.a) == 255 ? text : text + std::format("{:02X}", byte(color.a));
}

std::vector<std::string> readTheme(const Json& file, Theme& theme)
{
    theme = darkTheme();
    if (!file.object())
    {
        return {std::format("line {}: expected a theme, in {{ }}", file.line())};
    }
    std::vector<std::string> problems;
    if (const Json* base = file.find("base")) // first, wherever it's written
    {
        std::optional<Theme> found = base->string() ? builtInTheme(*base->string()) : std::nullopt;
        if (found)
        {
            theme = *found;
        }
        else
        {
            problems.push_back(std::format("line {}: \"base\" must be \"dark\" or \"light\"", base->line()));
        }
    }
    for (const auto& [name, value] : *file.object())
    {
        if (name == "base")
        {
            continue;
        }
        auto entry = std::ranges::find(colorList, name, &ThemeColor::name);
        std::optional<render::Color> color = value.string() ? parseColor(*value.string()) : std::nullopt;
        if (entry == std::end(colorList))
        {
            problems.push_back(std::format("line {}: there's no color called \"{}\"", value.line(), name));
        }
        else if (!color)
        {
            problems.push_back(std::format("line {}: \"{}\" must be a color such as \"#1E90FF\"", value.line(), name));
        }
        else
        {
            theme.*entry->color = *color;
        }
    }
    return problems;
}

std::string newThemeFile(std::string_view name, std::string_view base)
{
    return newThemeFile(name, base, builtInTheme(base).value_or(darkTheme()));
}

std::string newThemeFile(std::string_view name, std::string_view base, const Theme& colors)
{
    std::string text = std::format(R"(// A theme. To use it, put this in settings.json (Ctrl+,):
//     "theme": "{0}"
// It applies as soon as this file is saved.
//
// It starts out as "base", a built-in theme ("dark" or "light"). To change
// a color, remove the // in front of it. Colors are "#RRGGBB", or
// "#RRGGBBAA" to make them translucent.
{{
    "base": "{1}",

)",
                                   name, base);
    const Theme baseColors = builtInTheme(base).value_or(darkTheme());
    for (const ThemeColor& color : colorList)
    {
        std::string value = colorText(colors.*color.color);
        bool given = value != colorText(baseColors.*color.color);
        std::string entry = std::format("\"{}\": \"{}\",", color.name, value);
        text += std::format("    {}{:<{}}", given ? "" : "// ", entry, given ? 34 : 31);
        text += color.description.empty() ? "" : std::format(" // {}", color.description);
        text.erase(text.find_last_not_of(' ') + 1);
        text += '\n';
    }
    return text + "}\n";
}

} // namespace osmium::editor
