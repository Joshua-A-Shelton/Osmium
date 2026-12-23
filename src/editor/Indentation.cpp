#include "editor/Indentation.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <format>

namespace osmium::editor {

namespace {

constexpr size_t mostText = 256 * 1024; // bytes
constexpr size_t widestLevel = 8;

} // namespace

std::optional<FoundIndentation> findIndentation(std::string_view text)
{
    text = text.substr(0, mostText);
    size_t withTabs = 0;
    size_t withSpaces = 0;
    std::array<size_t, widestLevel + 1> steps{}; // how often a line is that much further in or out than the last
    size_t before = 0;
    while (!text.empty())
    {
        std::string_view line = text.substr(0, text.find('\n'));
        text.remove_prefix(std::min(text.size(), line.size() + 1));
        size_t blanks = line.find_first_not_of(" \t\r");
        if (blanks == std::string_view::npos)
        {
            continue;
        }
        if (line[0] == '\t')
        {
            ++withTabs;
            continue;
        }
        size_t spaces = line.find_first_not_of(' ');
        withSpaces += spaces > 1 ? 1 : 0; // one is a comment's " *"
        size_t step = spaces > before ? spaces - before : before - spaces;
        if (step > 1 && step <= widestLevel)
        {
            ++steps[step];
        }
        before = spaces;
    }
    if (withTabs > withSpaces)
    {
        return FoundIndentation{.tabs = true};
    }
    auto most = std::ranges::max_element(steps); // of equals, the narrower one
    if (*most == 0)
    {
        return std::nullopt;
    }
    return FoundIndentation{.width = static_cast<size_t>(most - steps.begin())};
}

std::string indentationName(const Indentation& indentation)
{
    return indentation.tabs         ? "Tabs"
           : indentation.width == 1 ? "1 space"
                                    : std::format("{} spaces", indentation.width);
}

std::optional<FoundIndentation> indentationNamed(std::string_view name)
{
    if (name == "Tabs")
    {
        return FoundIndentation{.tabs = true};
    }
    size_t width = 0;
    std::from_chars(name.data(), name.data() + name.size(), width);
    return width > 0 ? std::optional(FoundIndentation{.width = width}) : std::nullopt;
}

} // namespace osmium::editor
