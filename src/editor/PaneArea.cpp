#include "editor/PaneArea.h"

#include "editor/TabDrag.h"
#include "ui/Box.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <map>
#include <utility>

namespace osmium::editor {

namespace {

// In logical pixels.
constexpr float dividerGrabSize = 7.0f; // wider than the line that's drawn, to be easy to hit
constexpr float smallestPane = 80.0f;   // that a divider can be dragged to

} // namespace

// One pane: its tabs above its text.
class PaneArea::PaneView : public ui::Box
{
public:
    PaneView(uint64_t paneNumber, TextPainter& painter, const Theme& theme, const TextViewStyle& style)
        : Box(ui::Direction::Column), number(paneNumber), tabBar(add(std::make_unique<TabBar>(painter, theme))),
          view(add(std::make_unique<TextView>(painter, theme, style)))
    {
        tabBar.setLength(ui::Length::natural());
    }

    const uint64_t number;
    TabBar& tabBar;
    TextView& view;
};

// The line between two panes. It's wider to the pointer than to the eye.
class PaneArea::Divider : public ui::Widget
{
public:
    Divider(PaneArea& paneArea, const PaneLayout::DividerPlace& divider)
        : id(divider.divider), direction(divider.direction), area(paneArea)
    {
    }

    Result<void> draw(render::DrawList& list) override
    {
        bool lit = hovered || dragging;
        float thickness = area.dividerThickness() * (lit ? 3.0f : 1.0f);
        const ui::Rect& r = bounds();
        render::Color color = lit ? area.theme.accent : area.theme.border;
        if (direction == ui::Direction::Row)
        {
            list.addRect(std::round(r.x + (r.width - thickness) / 2.0f), r.y, thickness, r.height, color);
        }
        else
        {
            list.addRect(r.x, std::round(r.y + (r.height - thickness) / 2.0f), r.width, thickness, color);
        }
        return {};
    }

    bool handleEvent(const platform::Event& event) override
    {
        using platform::EventType;
        float at = direction == ui::Direction::Row ? event.x : event.y;
        const ui::Rect& r = bounds();
        switch (event.type)
        {
        case EventType::MouseDown:
            if (event.button != platform::MouseButton::Left)
            {
                return true;
            }
            if (event.clicks == 2)
            {
                area.workspace.evenOut(area.window, id);
                area.requestLayout();
                return true;
            }
            dragging = true;
            grabbedAt = at - (direction == ui::Direction::Row ? r.x + r.width / 2.0f : r.y + r.height / 2.0f);
            requestRedraw();
            return true;
        case EventType::MouseMoved:
            if (dragging)
            {
                area.dragDivider(id, at - grabbedAt);
            }
            if (!hovered)
            {
                hovered = true;
                requestRedraw();
            }
            return true;
        case EventType::MouseUp:
            if (event.button == platform::MouseButton::Left)
            {
                dragging = false;
                requestRedraw();
            }
            return true;
        default:
            return false;
        }
    }

    void pointerLeft() override
    {
        hovered = false;
        requestRedraw();
    }

    platform::PointerShape pointerShape(float, float) const override
    {
        return direction == ui::Direction::Row ? platform::PointerShape::ResizeSideways
                                               : platform::PointerShape::ResizeUpDown;
    }

    const PaneLayout::Divider id;
    const ui::Direction direction;

private:
    PaneArea& area;
    bool hovered = false;
    bool dragging = false;
    float grabbedAt = 0; // from the divider's middle, so it doesn't jump to the pointer
};

PaneArea::PaneArea(TextPainter& textPainter, const Theme& colors, Workspace& shownWorkspace,
                   uint64_t shownWindow, std::string emptyMessage)
    : painter(textPainter), theme(colors), workspace(shownWorkspace), window(shownWindow), message(std::move(emptyMessage))
{
    sync();
}

PaneArea::~PaneArea() = default;

void PaneArea::sync()
{
    PaneLayout::Places places = workspace.layout(window).place(bounds(), dividerThickness());

    // The panes: the ones that are still there keep their widgets.
    std::vector<PaneView*> old = std::exchange(paneViews, {});
    bool rearranged = old.size() != places.panes.size();
    for (const PaneLayout::PanePlace& place : places.panes)
    {
        auto found = std::ranges::find_if(old, [&](const PaneView* v) { return v && v->number == place.pane; });
        if (found != old.end())
        {
            paneViews.push_back(std::exchange(*found, nullptr));
            continue;
        }
        rearranged = true;
        PaneView& added = add(std::make_unique<PaneView>(place.pane, painter, theme, style));
        reportTabClicks(added.tabBar);
        added.view.setMessage(message);
        added.view.setCaretVisible(caretVisible);
        added.view.setOnFocused([this, pane = place.pane] { workspace.focusPane(pane); });
        added.view.setOnChanged([this] {
            if (onChanged)
            {
                onChanged();
            }
        });
        added.view.setOnError([this](const Error& error) {
            if (onError)
            {
                onError(error);
            }
        });
        paneViews.push_back(&added);
    }
    for (PaneView* gone : old)
    {
        if (gone)
        {
            gone->view.setTextState(nullptr); // it may be about to go too
            removed.push_back(remove(*gone));
        }
    }
    if (rearranged)
    {
        rebuildDividers(places);
    }

    if (titleTabs && !tabsInTitle())
    {
        titleTabs->setTabs({}, 0);
    }

    // What each one shows. Names are told apart among all open files.
    std::vector<std::filesystem::path> paths;
    for (const auto& file : workspace.files().files())
    {
        paths.push_back(file->buffer.path());
    }
    std::vector<std::string> names = shortNames(paths);
    std::map<uint64_t, std::string> nameOf;
    for (size_t i = 0; i < names.size(); ++i)
    {
        nameOf[workspace.files().files()[i]->number] = names[i];
    }
    for (PaneView* paneView : paneViews)
    {
        const Pane& pane = *workspace.findPane(paneView->number);
        std::vector<TabBar::Tab> tabs;
        for (const std::unique_ptr<Tab>& tab : pane.tabs)
        {
            tabs.push_back({tab->number, nameOf[tab->file.number], tab->file.buffer.modified()});
        }
        if (tabsInTitle())
        {
            titleTabs->setTabs(std::exchange(tabs, {}), pane.active);
        }
        paneView->tabBar.setTabs(std::move(tabs), pane.active);
        paneView->tabBar.setFocused(&pane == &workspace.focusedPane(window));
        Tab* active = pane.activeTab();
        paneView->view.setTextState(active ? &active->state : nullptr);
    }
}

void PaneArea::reportTabClicks(TabBar& tabBar)
{
    tabBar.setOnActivate([this](uint64_t tab) { workspace.activate(tab); });
    tabBar.setOnClose([this](uint64_t tab) { workspace.closeTab(tab); });
}

void PaneArea::setTitleTabs(TabBar* tabs, const ui::Widget* area)
{
    if (titleTabs && titleTabs != tabs)
    {
        titleTabs->setTabs({}, 0);
    }
    titleTabs = tabs;
    titleArea = area;
    if (tabs)
    {
        reportTabClicks(*tabs);
    }
    sync();
}

void PaneArea::detach()
{
    for (PaneView* paneView : paneViews)
    {
        paneView->view.setTextState(nullptr);
    }
}

void PaneArea::rebuildDividers(const PaneLayout::Places& places)
{
    // Added after the panes, so they're on top of them.
    for (Divider* divider : dividers)
    {
        removed.push_back(remove(*divider));
    }
    dividers.clear();
    for (const PaneLayout::DividerPlace& place : places.dividers)
    {
        dividers.push_back(&add(std::make_unique<Divider>(*this, place)));
    }
    requestLayout();
}

TextView& PaneArea::focusedView() const
{
    uint64_t focused = workspace.focusedPane(window).number;
    return (*std::ranges::find(paneViews, focused, &PaneView::number))->view;
}

float PaneArea::dividerThickness() const
{
    return std::max(1.0f, std::round(displayScale()));
}

void PaneArea::layout()
{
    PaneLayout::Places places = workspace.layout(window).place(bounds(), dividerThickness());
    for (PaneView* paneView : paneViews)
    {
        auto found = std::ranges::find(places.panes, paneView->number, &PaneLayout::PanePlace::pane);
        if (found != places.panes.end())
        {
            place(*paneView, found->rect);
        }
    }
    float extra = std::round((dividerGrabSize * displayScale() - dividerThickness()) / 2.0f);
    for (Divider* divider : dividers)
    {
        auto found = std::ranges::find(places.dividers, divider->id, &PaneLayout::DividerPlace::divider);
        if (found == places.dividers.end())
        {
            continue;
        }
        ui::Rect r = found->rect;
        if (divider->direction == ui::Direction::Row)
        {
            r.x -= extra;
            r.width += 2 * extra;
        }
        else
        {
            r.y -= extra;
            r.height += 2 * extra;
        }
        place(*divider, r);
    }
}

void PaneArea::dragDivider(PaneLayout::Divider divider, float position)
{
    PaneLayout::Places places = workspace.layout(window).place(bounds(), dividerThickness());
    auto found = std::ranges::find(places.dividers, divider, &PaneLayout::DividerPlace::divider);
    if (found == places.dividers.end())
    {
        return;
    }
    // Both sides keep a usable size, or half each if there isn't room.
    float length = found->end - found->start - dividerThickness();
    float least = std::min(smallestPane * displayScale(), length / 2.0f);
    float before = std::clamp(position - dividerThickness() / 2.0f - found->start, least, length - least);
    if (length > 0)
    {
        workspace.moveDivider(window, divider, static_cast<double>(before) / static_cast<double>(length));
        requestLayout();
    }
}

// --- Dropping tabs ----------------------------------------------------------------

std::optional<PaneArea::Landing> PaneArea::landing(const ui::Drag& drag, float x, float y) const
{
    if (drag.kind() != TabDrag::dragKind)
    {
        return std::nullopt;
    }
    const TabDrag& tabDrag = static_cast<const TabDrag&>(drag);
    uint64_t tab = tabDrag.tab.id;
    auto onTabs = [&](uint64_t pane, const TabBar& tabBar) {
        size_t index = tabBar.dropIndex(tabDrag.tab, x - tabDrag.grabbedAt);
        return Landing{pane, std::nullopt, index, {.rect = tabBar.bounds(), .shownByWidget = true}, &tabBar};
    };
    if (tabsInTitle() && titleArea->bounds().contains(x, y))
    {
        return onTabs(paneViews.front()->number, *titleTabs);
    }
    // Not simply the widget under the pointer: that may be a divider, which
    // lies over the edges of the panes beside it.
    auto found = std::ranges::find_if(paneViews, [&](const PaneView* v) { return v->bounds().contains(x, y); });
    if (found == paneViews.end())
    {
        return std::nullopt;
    }
    const PaneView& paneView = **found;
    const Pane& pane = *workspace.findPane(paneView.number);
    if (paneView.tabBar.bounds().contains(x, y))
    {
        return onTabs(pane.number, paneView.tabBar);
    }
    // Places where nothing would change aren't offered.
    bool isHere = pane.find(tab) != nullptr;
    if (std::optional<Side> side = edgeNear(paneView.view.bounds(), x, y))
    {
        return isHere && pane.tabs.size() == 1
                   ? std::nullopt
                   : std::optional(Landing{pane.number, side, 0, {halfOf(paneView.bounds(), *side)}});
    }
    return isHere ? std::nullopt
                  : std::optional(Landing{pane.number, std::nullopt, pane.tabs.size(), {paneView.bounds()}});
}

std::optional<ui::DropPlace> PaneArea::dropPlace(const ui::Drag& drag, float x, float y) const
{
    std::optional<Landing> to = landing(drag, x, y);
    return to ? std::optional(to->place) : std::nullopt;
}

void PaneArea::dragMoved(const ui::Drag* drag, float x, float y)
{
    bool isTab = drag && drag->kind() == TabDrag::dragKind;
    std::optional<Landing> to = isTab ? landing(*drag, x, y) : std::nullopt;
    auto tell = [&](TabBar& tabBar) {
        if (!isTab)
        {
            tabBar.setDragged(std::nullopt);
            return;
        }
        const TabDrag& tabDrag = static_cast<const TabDrag&>(*drag);
        tabBar.setDragged(TabBar::Dragged{tabDrag.tab, x - tabDrag.grabbedAt, to && to->tabBar == &tabBar});
    };
    for (PaneView* paneView : paneViews)
    {
        tell(paneView->tabBar);
    }
    if (titleTabs)
    {
        tell(*titleTabs);
    }
}

void PaneArea::drop(const ui::Drag& drag, float x, float y)
{
    if (std::optional<Landing> to = landing(drag, x, y))
    {
        uint64_t tab = static_cast<const TabDrag&>(drag).tab.id;
        to->side ? workspace.moveTabBeside(tab, to->pane, *to->side) : workspace.moveTabTo(tab, to->pane, to->index);
    }
}

void PaneArea::setStyle(const TextViewStyle& newStyle)
{
    style = newStyle;
    for (PaneView* paneView : paneViews)
    {
        paneView->view.setStyle(style);
    }
}

void PaneArea::setCaretVisible(bool visible)
{
    caretVisible = visible;
    for (PaneView* paneView : paneViews)
    {
        paneView->view.setCaretVisible(visible);
    }
}

void PaneArea::setOnChanged(std::function<void()> callback)
{
    onChanged = std::move(callback);
}

void PaneArea::setOnError(std::function<void(const Error&)> callback)
{
    onError = std::move(callback);
}

Result<void> PaneArea::draw([[maybe_unused]] render::DrawList& list)
{
    removed.clear();
    return {};
}

} // namespace osmium::editor
