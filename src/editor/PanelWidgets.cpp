#include "editor/PanelWidgets.h"

#include <utility>

namespace osmium::editor {

std::string_view panelTitle(PanelKind panel)
{
    switch (panel)
    {
    case PanelKind::Files:
        return "Files";
    case PanelKind::Search:
        return "Search";
    case PanelKind::Problems:
        return "Problems";
    case PanelKind::References:
        return "References";
    case PanelKind::Plugins:
        return "Plugins";
    }
    return {};
}

void PanelWidgets::add(PanelKind panel, std::unique_ptr<Panel> widget)
{
    Panel* pointer = widget.get();
    entries[panel] = {pointer, std::move(widget)};
}

Panel& PanelWidgets::widget(PanelKind panel) const
{
    return *entries.find(panel)->second.widget;
}

void PanelWidgets::moveInto(PanelKind panel, ui::Widget& parent)
{
    Entry& entry = entries.find(panel)->second;
    ui::Widget* shownBy = entry.widget->parent();
    if (shownBy == &parent)
    {
        return;
    }
    if (shownBy)
    {
        entry.kept = shownBy->remove(*entry.widget);
    }
    parent.add(std::move(entry.kept));
}

void PanelWidgets::takeBack(PanelKind panel, ui::Widget& parent)
{
    Entry& entry = entries.find(panel)->second;
    if (entry.widget->parent() == &parent)
    {
        entry.kept = parent.remove(*entry.widget);
    }
}

} // namespace osmium::editor
