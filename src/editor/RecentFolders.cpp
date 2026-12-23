#include "editor/RecentFolders.h"

#include "core/File.h"
#include "core/Fuzzy.h"

#include <algorithm>
#include <optional>
#include <string>
#include <tuple>
#include <utility>

namespace osmium::editor {

RecentFoldersList::RecentFoldersList(std::vector<std::filesystem::path> list) : folders(std::move(list))
{
    setQuery("");
}

void RecentFoldersList::setQuery(std::string_view query)
{
    struct Found
    {
        PickerRow row;
        bool inName;
        int score;
    };
    std::vector<Found> found;
    for (const std::filesystem::path& folder : folders)
    {
        std::string path = pathText(folder);
        std::string name = folder.has_filename() ? pathText(folder.filename()) : path;
        PickerRow row = {.choice = path, .title = name, .detail = path};
        if (std::optional<FuzzyMatch> match = fuzzyMatch(query, name))
        {
            row.titleMatches = std::move(match->positions);
            found.push_back({std::move(row), true, match->score});
        }
        else if ((match = fuzzyMatch(query, path)))
        {
            row.detailMatches = std::move(match->positions);
            found.push_back({std::move(row), false, match->score});
        }
    }
    // Of equally good ones, the latest first.
    std::ranges::stable_sort(found, [](const Found& a, const Found& b) {
        return std::tuple(a.inName, a.score) > std::tuple(b.inName, b.score);
    });
    std::vector<PickerRow> rows;
    for (Found& each : found)
    {
        rows.push_back(std::move(each.row));
    }
    setRows(std::move(rows));
}

} // namespace osmium::editor
