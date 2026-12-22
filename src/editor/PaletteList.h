#pragma once

// What the command palette shows (CommandPalette.h draws it): entries
// filtered by what's typed, the best matches first, and which one is
// selected. GPU-free, so it's unit tested.

#include "core/Fuzzy.h"

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace osmium::ui {
class Keymap;
}

namespace osmium::editor {

struct PaletteEntry
{
    std::string name;  // the command's
    std::string title; // what's shown, and matched against
    std::string keys;  // its shortcut, or ""
};

// Every command that makes sense in the palette: the `recent` ones first
// (the latest first), then the others by title. `contexts` are those around
// the focus: they decide which shortcuts apply.
std::vector<PaletteEntry> paletteEntries(std::span<const std::string> recent, const ui::Keymap& keymap,
                                         std::span<const std::string_view> contexts);

class PaletteList
{
public:
    struct Row
    {
        size_t entry = 0;              // index into the entries
        std::vector<size_t> positions; // the matched bytes of its title
    };

    explicit PaletteList(std::vector<PaletteEntry> entries);

    // Filters by what's typed, and selects the best match. With nothing
    // typed, all the entries are there, in their own order.
    void setQuery(std::string_view query);

    std::span<const Row> rows() const
    {
        return rowList;
    }
    const PaletteEntry& entryOf(size_t row) const
    {
        return entries[rowList[row].entry];
    }

    // The selected row. Meaningless if there are no rows.
    size_t selected() const
    {
        return selectedRow;
    }
    void select(size_t row);
    // One row up or down goes on at the other end; a page stops there.
    void moveSelection(long rows);

private:
    std::vector<PaletteEntry> entries;
    std::vector<Row> rowList;
    size_t selectedRow = 0;
};

} // namespace osmium::editor
