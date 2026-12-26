#pragma once

// What the command palette shows (a Picker draws it): the commands, by
// their titles, each with its shortcut.

#include "editor/PickerList.h"
#include "editor/PluginDescription.h"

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
// the focus: they decide which shortcuts apply. `more` are plugins' commands.
std::vector<PaletteEntry> paletteEntries(std::span<const std::string> recent, const ui::Keymap& keymap,
                                         std::span<const std::string_view> contexts,
                                         std::span<const PluginCommand> more = {});

class PaletteList : public PickerList
{
public:
    explicit PaletteList(std::vector<PaletteEntry> entries);

    std::string_view prompt() const override
    {
        return "Type to find a command";
    }
    std::string_view emptyText() const override
    {
        return "No matching command";
    }
    // With nothing typed, all the entries are there, in their own order.
    void setQuery(std::string_view query) override;

private:
    std::vector<PaletteEntry> entries;
};

} // namespace osmium::editor
