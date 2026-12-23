#include "editor/PaletteList.h"

#include "editor/Commands.h"
#include "ui/Keymap.h"

#include <algorithm>
#include <utility>

namespace osmium::editor {

std::vector<PaletteEntry> paletteEntries(std::span<const std::string> recent, const ui::Keymap& keymap,
                                         std::span<const std::string_view> contexts)
{
    std::vector<PaletteEntry> entries;
    for (const Command& command : commands())
    {
        if (!command.name.starts_with("palette.") && !command.name.starts_with("menu.") &&
            !command.name.starts_with("tree.") && !command.name.starts_with("naming."))
        {
            entries.push_back({std::string(command.name), std::string(command.title),
                               ui::keysText(keymap.keysFor(command.name, contexts))});
        }
    }
    auto place = [&](const PaletteEntry& entry) { return std::ranges::find(recent, entry.name) - recent.begin(); };
    std::ranges::sort(entries, [&](const PaletteEntry& a, const PaletteEntry& b) {
        return std::pair(place(a), std::string_view(a.title)) < std::pair(place(b), std::string_view(b.title));
    });
    return entries;
}

PaletteList::PaletteList(std::vector<PaletteEntry> list) : entries(std::move(list))
{
    setQuery("");
}

void PaletteList::setQuery(std::string_view query)
{
    struct Scored
    {
        Row row;
        int score;
        size_t length;
    };
    std::vector<Scored> found;
    bool typed = query.find_first_not_of(' ') != std::string_view::npos;
    for (size_t i = 0; i < entries.size(); ++i)
    {
        if (std::optional<FuzzyMatch> match = fuzzyMatch(query, entries[i].title))
        {
            found.push_back({{i, std::move(match->positions)}, match->score, typed ? entries[i].title.size() : 0});
        }
    }
    // Of equally good matches the shorter title is the closer one; then the
    // entries' own order decides, so recent ones come first.
    std::ranges::stable_sort(found, [](const Scored& a, const Scored& b) {
        return std::pair(-a.score, a.length) < std::pair(-b.score, b.length);
    });
    rowList.clear();
    for (Scored& scored : found)
    {
        rowList.push_back(std::move(scored.row));
    }
    selectedRow = 0;
}

void PaletteList::select(size_t row)
{
    if (row < rowList.size())
    {
        selectedRow = row;
    }
}

void PaletteList::moveSelection(long rows)
{
    if (rowList.empty())
    {
        return;
    }
    long last = static_cast<long>(rowList.size()) - 1;
    long to = static_cast<long>(selectedRow) + rows;
    if (rows == 1 || rows == -1)
    {
        to = to < 0 ? last : to > last ? 0 : to;
    }
    selectedRow = static_cast<size_t>(std::clamp(to, 0L, last));
}

} // namespace osmium::editor
