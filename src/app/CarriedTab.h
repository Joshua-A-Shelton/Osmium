#pragma once

// A tab that's being dragged from window to window (spec §10.5).
//
// Inside one window a drag is its ui::Tree's. When the pointer leaves the
// window, the tab gets a window of its own, right away, and the system
// carries that along with the pointer (platform::startWindowDrag). Over
// another Osmium window that would take the tab, the carried window turns
// invisible and the other shows where the tab would go. So to the Workspace
// there's nothing special about it: the tab moves to a new window at the
// start, and perhaps to another at the end.

#include "app/AppWindow.h"
#include "editor/Workspace.h"
#include "platform/Event.h"
#include "ui/Drag.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>

namespace osmium::app {

class CarriedTab
{
public:
    // Finds a window by its number in the workspace, or gives null.
    using FindWindow = std::function<AppWindow*(uint64_t number)>;
    CarriedTab(editor::Workspace& workspace, FindWindow findWindow);

    // The drag has just left `from`: gives the tab its own window, in the
    // workspace. Returns that one's number, or 0 if the tab is gone.
    uint64_t takeFrom(const AppWindow& from, std::unique_ptr<ui::Drag> drag);
    // Once that window is there: the system takes over.
    void begin();
    bool isActive() const // since takeFrom()
    {
        return drag != nullptr;
    }
    // One of the Drag events, and the window it's for (or null).
    void handleEvent(const platform::Event& event, AppWindow* target);

private:
    void leaveTarget();
    void end();
    void putBack();

    editor::Workspace& workspace;
    FindWindow findWindow;
    std::unique_ptr<ui::Drag> drag; // null if nothing is carried
    bool begun = false;
    uint64_t source = 0;  // the window the drag began in
    uint64_t carried = 0; // the tab's own
    uint64_t target = 0;  // the one it's over, or 0
    // Where the tab was, for Escape.
    uint64_t oldPane = 0;
    size_t oldIndex = 0;
};

} // namespace osmium::app
