#include "editor/PaneArea.h"

#include "editor/TabDrag.h"
#include "ui/Box.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <map>
#include <string_view>
#include <utility>

namespace osmium::editor {

namespace {

// In logical pixels.
constexpr float dividerGrabSize = 7.0f; // wider than the line that's drawn, to be easy to hit
constexpr float smallestPane = 80.0f;   // that a divider can be dragged to

} // namespace

// One pane: its tabs, and below them its text or a panel.
class PaneArea::PaneView : public ui::Box
{
public:
    PaneView(uint64_t paneNumber, TextPainter& painter, TextPainter& textPainter, const Theme& theme, const TextViewStyle& style,
             FindSettings& findSettings, Finder::Host finderHost, BracketMatcher::Host bracketHost,
             LanguageServers& servers, Completion::Host completionHost)
        : Box(ui::Direction::Column), number(paneNumber), tabBar(add(std::make_unique<TabBar>(painter, theme))),
          finder(std::make_shared<Finder>(findSettings, std::move(finderHost))),
          brackets(std::make_shared<BracketMatcher>(std::move(bracketHost))), completion(std::move(completionHost)),
          findBox(add(std::make_unique<FindBox>(painter, theme, findSettings, *finder))),
          view(add(std::make_unique<TextView>(textPainter, painter, theme, servers, style)))
    {
        tabBar.setLength(ui::Length::natural());
        findBox.setLength(ui::Length::natural());
        view.setFinder(finder.get());
        view.setBrackets(brackets.get());
        view.setCompletion(&completion);
    }

    void showText(FileView* file, PanelWidgets& panels) // or its message, for null
    {
        letGoOfPanel(panels);
        if (keptView)
        {
            add(std::move(keptView));
        }
        setText(file);
        findBox.sync();
        finder->update();
        brackets->update(file ? &file->state : nullptr, file ? &file->file.highlighter : nullptr);
        completion.update();
    }
    void showPanel(PanelKind kind, PanelWidgets& panels)
    {
        if (panel && *panel != kind)
        {
            letGoOfPanel(panels);
        }
        if (!keptView)
        {
            setText(nullptr);
            keptView = remove(view);
        }
        panel = kind;
        panels.moveInto(kind, *this);
    }
    void letGoOf(PanelWidgets& panels) // of everything that isn't its own
    {
        setText(nullptr);
        letGoOfPanel(panels);
    }
    ui::Widget& content() const // the last child: the panel or the text
    {
        return *children().back();
    }
    TextView* text() const
    {
        return keptView ? nullptr : &view;
    }

    std::optional<PanelKind> shownPanel() const
    {
        return panel;
    }

    const uint64_t number;
    TabBar& tabBar;
    const std::shared_ptr<Finder> finder;
    const std::shared_ptr<BracketMatcher> brackets;
    Completion completion;
    FindBox& findBox;
    TextView& view;

private:
    void setText(FileView* file)
    {
        TextState* state = file ? &file->state : nullptr;
        if (state != finder->textState())
        {
            findBox.leaveFields(); // another file is there to be typed in
        }
        view.setTextState(state, file ? &file->file.highlighter : nullptr, file ? &file->file.problems : nullptr);
        finder->setTextState(state);
        completion.setText(state, file ? &file->file.highlighter : nullptr);
        if (!state)
        {
            brackets->update(nullptr, nullptr);
        }
    }
    void letGoOfPanel(PanelWidgets& panels)
    {
        if (panel)
        {
            panels.takeBack(*panel, *this); // if another pane hasn't taken it
            panel.reset();
        }
    }

    std::optional<PanelKind> panel;       // that's shown
    std::unique_ptr<ui::Widget> keptView; // the text's, meanwhile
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

PaneArea::PaneArea(TextPainter& interfacePainter, TextPainter& filePainter, const Theme& colors, Workspace& shownWorkspace,
                   PanelWidgets& panelWidgets, Finding findingNeeds, Code codeNeeds, uint64_t shownWindow, std::string emptyMessage)
    : painter(interfacePainter), textPainter(filePainter), theme(colors), workspace(shownWorkspace), panels(panelWidgets),
      finding(std::move(findingNeeds)), code(std::move(codeNeeds)), window(shownWindow),
      message(std::move(emptyMessage))
{
    sync();
}

PaneArea::~PaneArea() = default;

PaneLayout::Units PaneArea::units() const
{
    return {dividerThickness(), displayScale()};
}

PaneLayout::Places PaneArea::places() const
{
    return workspace.layout(window).place(bounds(), units());
}

void PaneArea::sync()
{
    PaneLayout::Places places = this->places();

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
        // The jobs' results reach it only while it's there, but these may
        // still be called while it's being taken out.
        Finder::Host finderHost = {
            .runInBackground = finding.runInBackground,
            .changed = [this, pane = place.pane] { textChanged(pane, false); },
            .moved = [this, pane = place.pane] { textChanged(pane, true); },
            .tell = [this](const std::string& text) { workspace.files().showMessage(text); },
        };
        BracketMatcher::Host bracketHost = {
            .runInBackground = finding.runInBackground,
            .changed = [this, pane = place.pane] { textChanged(pane, false); },
            .moved = [this, pane = place.pane] { textChanged(pane, true); },
        };
        LanguageServers& servers = code.servers;
        Completion::Host completionHost = {
            .ask = [&servers](const Buffer& buffer, size_t offset,
                              std::function<void(std::vector<Suggestion>)> answer) {
                return servers.suggest(buffer, offset, std::move(answer));
            },
            .cancel = [&servers](uint64_t question) { servers.cancel(question); },
            .starters = [&servers](const Buffer& buffer) { return servers.suggestionStarters(buffer); },
            .changed = [this, pane = place.pane] { textChanged(pane, false); },
            .tell = [this](const std::string& text) { workspace.files().showMessage(text); },
        };
        PaneView& added = add(std::make_unique<PaneView>(place.pane, painter, textPainter, theme, style, finding.settings,
                                                         std::move(finderHost), std::move(bracketHost), servers,
                                                         std::move(completionHost)));
        reportTabClicks(added.tabBar);
        added.findBox.setOnFocused([this, pane = place.pane] { workspace.focusPane(pane); });
        added.findBox.setOnChanged([this] {
            if (onChanged)
            {
                onChanged();
            }
        });
        added.findBox.setOnError([this](const Error& error) {
            if (onError)
            {
                onError(error);
            }
        });
        added.view.setMessage(message);
        added.view.setCaretVisible(caretVisible);
        added.view.setOnFocused([this, pane = place.pane, &box = added.findBox] {
            box.leaveFields();
            workspace.focusPane(pane);
        });
        added.view.setOnChanged([this] {
            if (onChanged)
            {
                onChanged();
            }
        });
        added.view.setOnGoToDefinition([this] { code.goToDefinition(); });
        added.view.setRename(&code.rename, code.keysOf);
        added.view.setOnRename([this] { code.startRename(); });
        added.view.setOnTell(
            [this](const std::string& text, bool isError) { workspace.files().showMessage(text, isError); });
        added.view.setOnZoom([this](float notches) {
            if (onZoom)
            {
                onZoom(notches);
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
            gone->letGoOf(panels); // its text may be about to go too
            removed.push_back(remove(*gone));
        }
    }
    if (rearranged)
    {
        rebuildDividers(places);
    }
    else if (!std::ranges::equal(paneViews, places.panes, {}, &PaneView::bounds, &PaneLayout::PanePlace::rect))
    {
        requestLayout(); // a pane got its first file, say, and isn't fixed any more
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
            const FileView* view = tab->view();
            tabs.push_back(view ? TabBar::Tab{tab->number, nameOf[view->file.number], view->file.buffer.modified()}
                                : TabBar::Tab{tab->number, std::string(panelTitle(*tab->panel())), false});
        }
        if (tabsInTitle())
        {
            titleTabs->setTabs(std::exchange(tabs, {}), pane.active);
        }
        paneView->tabBar.setTabs(std::move(tabs), pane.active);
        paneView->tabBar.setFocused(&pane == &workspace.focusedPane(window));
        Tab* active = pane.activeTab();
        if (active && active->panel())
        {
            paneView->showPanel(*active->panel(), panels);
        }
        else
        {
            paneView->showText(active ? active->view() : nullptr, panels);
        }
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
        paneView->letGoOf(panels);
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

PaneArea::PaneView& PaneArea::focusedPaneView() const
{
    return **std::ranges::find(paneViews, workspace.focusedPane(window).number, &PaneView::number);
}

ui::Widget& PaneArea::focusedContent() const
{
    TextField* field = focusedField();
    return field ? *field : focusedPaneView().content();
}

TextField* PaneArea::focusedField() const
{
    const PaneView& paneView = focusedPaneView();
    std::optional<PanelKind> panel = paneView.shownPanel();
    return panel ? panels.widget(*panel).openField() : paneView.findBox.focusedField();
}

std::string PaneArea::findProblem() const
{
    return focusedPaneView().findBox.problem();
}

void PaneArea::textChanged(uint64_t pane, bool moved)
{
    auto found = std::ranges::find(paneViews, pane, &PaneView::number);
    if (found == paneViews.end())
    {
        return;
    }
    (*found)->findBox.requestRedraw();
    (*found)->view.requestRedraw();
    if (moved)
    {
        (*found)->view.revealCaret();
        if (onChanged)
        {
            onChanged();
        }
    }
}

bool PaneArea::runCommand(std::string_view name)
{
    if (!name.starts_with("find."))
    {
        return false;
    }
    if (!focusedText())
    {
        workspace.focusFiles(); // from a panel: it's about the file beside it
    }
    PaneView& paneView = focusedPaneView();
    return paneView.text() && paneView.findBox.runCommand(name);
}

TextView* PaneArea::focusedText() const
{
    return focusedPaneView().text();
}

float PaneArea::dividerThickness() const
{
    return std::max(1.0f, std::round(displayScale()));
}

void PaneArea::layout()
{
    PaneLayout::Places places = this->places();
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
    PaneLayout::Places places = this->places();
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
        workspace.moveDivider(window, *found, before, units());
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
    // Places where nothing would change aren't offered. In the empty pane, a
    // file goes in the middle, and a panel beside it, as the main window
    // keeps a pane for files.
    bool isHere = pane.find(tab) != nullptr;
    bool isEmpty = pane.tabs.empty();
    const Tab* dragged = workspace.findTab(tab);
    bool isPanel = dragged && dragged->panel();
    if (isEmpty && isPanel && !edgeNear(paneView.content().bounds(), x, y))
    {
        return std::nullopt;
    }
    if (std::optional<Side> side = edgeNear(paneView.content().bounds(), x, y); side && !(isEmpty && !isPanel))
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
    if (TextField* field = focusedField())
    {
        field->setCaretVisible(visible);
    }
}

void PaneArea::setOnChanged(std::function<void()> callback)
{
    onChanged = std::move(callback);
}

void PaneArea::setOnZoom(std::function<void(float notches)> callback)
{
    onZoom = std::move(callback);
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
