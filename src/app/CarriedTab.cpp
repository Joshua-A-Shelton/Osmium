#include "app/CarriedTab.h"

#include "editor/TabDrag.h"

#include <utility>

namespace osmium::app {

CarriedTab::CarriedTab(editor::Workspace& model, FindWindow find) : workspace(model), findWindow(std::move(find))
{
}

uint64_t CarriedTab::takeFrom(const AppWindow& from, std::unique_ptr<ui::Drag> taken)
{
    drag = std::move(taken);
    begun = false;
    source = from.number();
    target = 0;
    oldPane = 0;
    uint64_t tab = static_cast<const editor::TabDrag&>(*drag).tab.id;
    for (const std::unique_ptr<editor::Pane>& pane : workspace.panes())
    {
        for (size_t i = 0; i < pane->tabs.size(); ++i)
        {
            if (pane->tabs[i]->number == tab)
            {
                oldPane = pane->number;
                oldIndex = i;
            }
        }
    }
    if (oldPane == 0)
    {
        drag.reset(); // it was closed meanwhile
        return 0;
    }
    workspace.moveTabToNewWindow(tab); // if it's alone in one, that's carried
    carried = workspace.focusedWindow();
    return carried;
}

void CarriedTab::begin()
{
    if (!drag || begun)
    {
        return;
    }
    begun = true;
    AppWindow* from = findWindow(source);
    AppWindow* window = findWindow(carried);
    // If it can't be, it's as if the tab had been dropped here.
    if (!from || !window || !window->carryFrom(*from, static_cast<const editor::TabDrag&>(*drag).grabbedAt))
    {
        end();
    }
}

void CarriedTab::handleEvent(const platform::Event& event, AppWindow* over)
{
    using platform::EventType;
    if (!drag)
    {
        return;
    }
    if (event.type == EventType::DragMoved)
    {
        if (over && over->number() == carried)
        {
            over = nullptr; // Wayland says so at first, if the drag began there
        }
        uint64_t number = over ? over->number() : 0;
        if (number != target)
        {
            leaveTarget();
            target = number;
        }
        bool taken = over && over->visit(*drag, event.x, event.y);
        if (AppWindow* window = findWindow(carried))
        {
            window->setInvisible(taken);
        }
    }
    else if (event.type == EventType::DragDropped)
    {
        // The tab leaves its window with this, which closes.
        if (AppWindow* window = findWindow(target))
        {
            window->dropVisitor();
        }
        end();
    }
    else if (event.type == EventType::DragCancelled)
    {
        leaveTarget();
        putBack();
        end();
    }
}

void CarriedTab::leaveTarget()
{
    if (AppWindow* window = findWindow(target))
    {
        window->endVisit();
    }
    target = 0;
}

void CarriedTab::putBack()
{
    // Its pane may be gone, if this was the only tab there. Then the tab
    // keeps its window.
    if (workspace.findPane(oldPane))
    {
        workspace.moveTabTo(static_cast<const editor::TabDrag&>(*drag).tab.id, oldPane, oldIndex);
    }
}

void CarriedTab::end()
{
    leaveTarget();
    if (AppWindow* window = findWindow(carried))
    {
        window->setInvisible(false);
    }
    drag.reset();
}

} // namespace osmium::app
