#include "editor/PaletteList.h"

#include "core/Fuzzy.h"
#include "editor/Commands.h"
#include "ui/Keymap.h"

#include <algorithm>
#include <optional>
#include <utility>

namespace osmium::editor {

std::vector<PaletteEntry> paletteEntries(std::span<const std::string> recent, const ui::Keymap& keymap,
                                         std::span<const std::string_view> contexts,
                                         std::span<const PluginCommand> more)
{
    std::vector<PaletteEntry> entries;
    for (const Command& command : commands())
    {
        if (!command.name.starts_with("palette.") && !command.name.starts_with("menu.") &&
            !command.name.starts_with("tree.") && !command.name.starts_with("naming.") &&
            !command.name.starts_with("results.") && !command.name.starts_with("start.") &&
            !command.name.starts_with("rename."))
        {
            entries.push_back({std::string(command.name), std::string(command.title),
                               ui::keysText(keymap.keysFor(command.name, contexts))});
        }
    }
    for (const PluginCommand& command : more)
    {
        entries.push_back({command.name, command.title, ui::keysText(keymap.keysFor(command.name, contexts))});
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
        const PaletteEntry* entry;
        FuzzyMatch match;
        size_t length;
    };
    std::vector<Scored> found;
    bool typed = query.find_first_not_of(' ') != std::string_view::npos;
    for (const PaletteEntry& entry : entries)
    {
        if (std::optional<FuzzyMatch> match = fuzzyMatch(query, entry.title))
        {
            found.push_back({&entry, std::move(*match), typed ? entry.title.size() : 0});
        }
    }
    // Of equally good matches the shorter title is the closer one; then the
    // entries' own order decides, so recent ones come first.
    std::ranges::stable_sort(found, [](const Scored& a, const Scored& b) {
        return std::pair(-a.match.score, a.length) < std::pair(-b.match.score, b.length);
    });
    std::vector<PickerRow> rows;
    for (Scored& each : found)
    {
        rows.push_back({.choice = each.entry->name,
                        .title = each.entry->title,
                        .titleMatches = std::move(each.match.positions),
                        .keys = each.entry->keys});
    }
    setRows(std::move(rows));
}

} // namespace osmium::editor
