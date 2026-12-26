#pragma once

// Shows the panes of one of a Workspace's windows (spec §10.5): each with its
// tabs, and below them the active one's text or panel (§10.6), with the find
// box above it if it's open; and between
// them dividers, which can be dragged. It draws what the Workspace
// says and turns clicks into calls on it.
//
// A dragged tab can be dropped on any pane: on its tabs, to go to that
// place among them; near an edge of its text, to split it there; or in the
// middle, to go last in it.
//
// The widgets follow the model: after any change to it, sync() adds panes
// that are new, takes out ones that are gone, and updates the rest.

#include "core/Error.h"
#include "editor/FindBox.h"
#include "editor/Finder.h"
#include "editor/LanguageServers.h"
#include "editor/PanelWidgets.h"
#include "editor/Rename.h"
#include "editor/TabBar.h"
#include "editor/TextPainter.h"
#include "editor/TextView.h"
#include "editor/Theme.h"
#include "editor/Workspace.h"
#include "ui/Drag.h"
#include "ui/Widget.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace osmium::editor {

class PaneArea : public ui::Widget
{
public:
    // What finding needs: the settings all panes share, and a worker (which
    // is for matching brackets too).
    struct Finding
    {
        FindSettings& settings;
        std::function<void(Finder::Job)> runInBackground;
    };
    // What files' views need of language servers.
    struct Code
    {
        LanguageServers& servers;
        std::function<void()> goToDefinition; // of the name at the cursor
        Rename& rename;
        std::function<std::string(std::string_view command)> keysOf; // see TextView::setRename
        std::function<void()> startRename; // of the same name
    };
    // `textPainter` is for files' text. `message` is shown while nothing is open.
    PaneArea(TextPainter& painter, TextPainter& textPainter, const Theme& theme, Workspace& workspace, PanelWidgets& panels, Finding finding,
             Code code, uint64_t window, std::string message);
    ~PaneArea() override;

    void sync();
    // The window is gone from the workspace: lets go of its tabs and panels. After this
    // it can only be destroyed.
    void detach();
    // Shows the tabs there instead of above the text, as long as there's just
    // one pane; or never (null). `area` is what counts as being on them when
    // a tab is dropped.
    void setTitleTabs(TabBar* tabs, const ui::Widget* area);
    // What the window's focused pane shows, or a field there: it should have
    // the keyboard.
    ui::Widget& focusedContent() const;
    TextField* focusedField() const; // a panel's or the find box's, or null
    std::string findProblem() const; // see FindBox::problem
    TextView* focusedText() const; // the same, or null if it's a panel

    // For every pane's view, those made later included.
    void setStyle(const TextViewStyle& style);
    void setCaretVisible(bool visible);
    void setOnChanged(std::function<void()> callback); // as TextView's
    void setOnError(std::function<void(const Error&)> callback);
    void setOnZoom(std::function<void(float notches)> callback); // as TextView's

    Result<void> draw(render::DrawList& list) override;
    bool runCommand(std::string_view name) override; // finding
    std::optional<ui::DropPlace> dropPlace(const ui::Drag& drag, float x, float y) const override;
    void dragMoved(const ui::Drag* drag, float x, float y) override; // shows it on the tabs
    void drop(const ui::Drag& drag, float x, float y) override;

protected:
    void layout() override;

private:
    class PaneView;
    class Divider;

    // Where a dragged tab would go.
    struct Landing
    {
        uint64_t pane = 0;
        std::optional<Side> side; // a new pane there; if none, among its tabs:
        size_t index = 0;
        ui::DropPlace place;
        const TabBar* tabBar = nullptr; // if it's on the tabs
    };
    std::optional<Landing> landing(const ui::Drag& drag, float x, float y) const;

    bool tabsInTitle() const
    {
        return titleTabs && paneViews.size() == 1;
    }
    void reportTabClicks(TabBar& tabBar);
    // The finder of that pane, or what matches its brackets, has something new.
    void textChanged(uint64_t pane, bool moved);
    float dividerThickness() const;
    PaneLayout::Units units() const;
    PaneLayout::Places places() const; // where everything belongs now
    PaneView& focusedPaneView() const;
    void rebuildDividers(const PaneLayout::Places& places);
    void dragDivider(PaneLayout::Divider divider, float position);

    TextPainter& painter;
    TextPainter& textPainter;
    const Theme& theme;
    Workspace& workspace;
    PanelWidgets& panels;
    Finding finding;
    Code code;
    const uint64_t window; // which of the workspace's
    std::string message;
    TextViewStyle style;
    bool caretVisible = true;
    std::function<void()> onChanged;
    std::function<void(const Error&)> onError;
    std::function<void(float notches)> onZoom;

    std::vector<PaneView*> paneViews; // in the order of PaneLayout::panes()
    std::vector<Divider*> dividers;   // on top of the panes
    TabBar* titleTabs = nullptr;
    const ui::Widget* titleArea = nullptr;
    // Taken out by sync(), which one of their own events may have led to:
    // destroyed only at the next draw().
    std::vector<std::unique_ptr<ui::Widget>> removed;
};

} // namespace osmium::editor
