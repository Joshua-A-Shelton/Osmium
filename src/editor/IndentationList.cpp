#include "editor/IndentationList.h"

#include "core/Fuzzy.h"

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace osmium::editor {

IndentationList::IndentationList(Indentation currentOne) : current(currentOne)
{
    setQuery("");
    for (size_t i = 0; i < rows().size(); ++i)
    {
        if (!rows()[i].detail.empty())
        {
            select(i);
        }
    }
}

void IndentationList::setQuery(std::string_view query)
{
    std::vector<PickerRow> found; // so few that they stay in their order
    for (size_t width = 0; width <= 8; ++width) // 0 is for tabs
    {
        std::string name = indentationName({.tabs = width == 0, .width = width});
        if (std::optional<FuzzyMatch> match = fuzzyMatch(query, name))
        {
            found.push_back({.choice = name,
                             .title = name,
                             .titleMatches = std::move(match->positions),
                             .detail = name == indentationName(current) ? "current" : ""});
        }
    }
    setRows(std::move(found));
}

} // namespace osmium::editor
