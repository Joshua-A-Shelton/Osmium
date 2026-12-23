#include "editor/EncodingList.h"

#include "core/Fuzzy.h"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace osmium::editor {

EncodingList::EncodingList(buffer::Encoding currentOne) : current(currentOne)
{
    setQuery("");
    select(static_cast<size_t>(std::ranges::find(buffer::allEncodings, current) - std::begin(buffer::allEncodings)));
}

void EncodingList::setQuery(std::string_view query)
{
    std::vector<PickerRow> rows; // so few that they stay in their order
    for (buffer::Encoding encoding : buffer::allEncodings)
    {
        std::string name(buffer::encodingName(encoding));
        if (std::optional<FuzzyMatch> match = fuzzyMatch(query, name))
        {
            rows.push_back({.choice = name,
                            .title = name,
                            .titleMatches = std::move(match->positions),
                            .detail = encoding == current ? "current" : ""});
        }
    }
    setRows(std::move(rows));
}

} // namespace osmium::editor
