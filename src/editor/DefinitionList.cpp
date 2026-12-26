#include "editor/DefinitionList.h"

#include "core/File.h"
#include "core/Fuzzy.h"

#include <algorithm>
#include <format>
#include <optional>
#include <utility>

namespace osmium::editor {

DefinitionList::DefinitionList(std::vector<Entry> list, Of listed) : entries(std::move(list)), what(listed)
{
    setQuery("");
}

void DefinitionList::setQuery(std::string_view query)
{
    struct Found
    {
        PickerRow row;
        int score;
    };
    std::vector<Found> found;
    for (size_t i = 0; i < entries.size(); ++i)
    {
        const Entry& entry = entries[i];
        size_t start = std::min(entry.text.find_first_not_of(" \t"), entry.text.size());
        std::string name = pathText(entry.file.filename());
        PickerRow row = {.choice = std::to_string(i),
                         .title = name,
                         .detail = std::format("{}   {}", entry.line + 1, entry.text.substr(start))};
        std::optional<FuzzyMatch> inName = fuzzyMatch(query, name);
        std::optional<FuzzyMatch> inDetail = inName ? std::nullopt : fuzzyMatch(query, row.detail);
        if (inName || inDetail)
        {
            int score = inName ? inName->score : inDetail->score;
            row.titleMatches = inName ? std::move(inName->positions) : std::vector<size_t>();
            row.detailMatches = inDetail ? std::move(inDetail->positions) : std::vector<size_t>();
            found.push_back({std::move(row), score});
        }
    }
    // Of equally good ones, in the server's order.
    std::ranges::stable_sort(found, std::greater(), &Found::score);
    std::vector<PickerRow> rows;
    for (Found& each : found)
    {
        rows.push_back(std::move(each.row));
    }
    setRows(std::move(rows));
}

} // namespace osmium::editor
