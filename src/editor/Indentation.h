#pragma once

// What one level of indentation is in a file (spec §8.5): a tab, or some
// spaces.

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace osmium::editor {

struct Indentation
{
    bool tabs = false;
    size_t width = 4; // columns; a tab's is the tab width
    bool operator==(const Indentation&) const = default;

    std::string level() const // one, as text
    {
        return tabs ? "\t" : std::string(width, ' ');
    }
    // Blanks up to this column. With tabs, spaces fill up what's left.
    std::string upTo(size_t column) const
    {
        return tabs ? std::string(column / width, '\t') + std::string(column % width, ' ') : std::string(column, ' ');
    }
};

// What a text's lines are indented with, going by its first few thousand.
// Nothing if they don't say.
struct FoundIndentation
{
    bool tabs = false;
    size_t width = 0; // for spaces
};
std::optional<FoundIndentation> findIndentation(std::string_view text);

// "Tabs" or "4 spaces", and back.
std::string indentationName(const Indentation& indentation);
std::optional<FoundIndentation> indentationNamed(std::string_view name);

} // namespace osmium::editor
