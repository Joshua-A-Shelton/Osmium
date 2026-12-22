#pragma once

// The panels' widgets (spec §10.6). There's one of each, for all windows
// together, made at the start. Whichever PaneArea shows a panel takes its
// widget over from where it was; while the panel is hidden, it's kept here.

#include "editor/Workspace.h"
#include "ui/Widget.h"

#include <map>
#include <memory>
#include <string_view>

namespace osmium::editor {

std::string_view panelTitle(PanelKind panel);

class PanelWidgets
{
public:
    void add(PanelKind panel, std::unique_ptr<ui::Widget> widget);
    ui::Widget& widget(PanelKind panel) const; // which must have been added
    // Makes it the last child of `parent`, unless it's a child already.
    void moveInto(PanelKind panel, ui::Widget& parent);
    // Out of `parent`, if it's still there.
    void takeBack(PanelKind panel, ui::Widget& parent);

private:
    struct Entry
    {
        ui::Widget* widget = nullptr;
        std::unique_ptr<ui::Widget> kept; // while no one shows it
    };
    std::map<PanelKind, Entry> entries;
};

} // namespace osmium::editor
