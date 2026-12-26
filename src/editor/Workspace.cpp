#include "editor/Workspace.h"

#include "core/File.h"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <ranges>
#include <utility>

namespace osmium::editor {

namespace {

void moveToFront(std::vector<uint64_t>& numbers, uint64_t number)
{
    auto found = std::ranges::find(numbers, number);
    if (found != numbers.end())
    {
        std::rotate(numbers.begin(), found, found + 1);
    }
}

} // namespace

Tab* Pane::find(uint64_t tab) const
{
    auto found = std::ranges::find_if(tabs, [&](const auto& t) { return t->number == tab; });
    return found != tabs.end() ? found->get() : nullptr;
}

bool Pane::hasOnlyPanels() const
{
    return !tabs.empty() && std::ranges::all_of(tabs, [](const auto& t) { return t->panel() != nullptr; });
}

Workspace::Workspace(Host workspaceHost, size_t tabWidth)
    : host(std::move(workspaceHost)),
      session(
          {
              .runInBackground = [this](FileSession::Job job) { host.runInBackground(std::move(job)); },
              .askUnsaved = [this](const std::filesystem::path& path) { return host.askUnsaved(path); },
              .askOverwrite = [this](const std::filesystem::path& path) { return host.askOverwrite(path); },
              .opened = [this](uint64_t file) { fileOpened(file); },
              .show = [this](uint64_t file) { showFile(file); },
              .saved = [this](const std::filesystem::path& path) { host.saved(path); },
              .watch = [this] { host.watch(); },
              .changed = [this] { host.changed(); },
          },
          tabWidth)
{
    uint64_t pane = ++lastNumber;
    windowList.push_back(std::make_unique<DocumentArea>(++lastNumber, PaneLayout(pane)));
    addPaneWithNumber(pane);
}

void Workspace::notify()
{
    Tab* active = activeTab();
    if (!active || active->view())
    {
        lastFileTab = active ? active->number : 0;
    }
    host.changed();
    if (uint64_t number = active ? active->number : 0; number != toldActive)
    {
        toldActive = number;
        host.activeChanged();
    }
}

// --- Windows --------------------------------------------------------------------

const DocumentArea* Workspace::findWindow(uint64_t number) const
{
    auto found = std::ranges::find_if(windowList, [&](const auto& w) { return w->number == number; });
    return found != windowList.end() ? found->get() : nullptr;
}

DocumentArea& Workspace::windowOf(uint64_t pane) const
{
    return **std::ranges::find_if(windowList,
                                  [&](const auto& w) { return std::ranges::contains(w->layout.panes(), pane); });
}

uint64_t Workspace::focusedWindow() const
{
    return windowOf(recentPanes.front()).number;
}

void Workspace::focusWindow(uint64_t number)
{
    if (findWindow(number))
    {
        focusPane(focusedPane(number).number);
    }
}

std::vector<uint64_t> Workspace::filesOnlyIn(uint64_t window) const
{
    std::vector<uint64_t> here;
    std::vector<uint64_t> elsewhere;
    for (const std::unique_ptr<Pane>& pane : paneList)
    {
        std::vector<uint64_t>& files = windowOf(pane->number).number == window ? here : elsewhere;
        for (const std::unique_ptr<Tab>& tab : pane->tabs)
        {
            const FileView* view = tab->view();
            if (view && !std::ranges::contains(files, view->file.number))
            {
                files.push_back(view->file.number);
            }
        }
    }
    std::erase_if(here, [&](uint64_t file) { return std::ranges::contains(elsewhere, file); });
    return here;
}

void Workspace::closeWindow(uint64_t number)
{
    if (!findWindow(number) || number == mainWindow())
    {
        return;
    }
    constexpr uint64_t notAFile = uint64_t{1} << 63; // files are numbered on their own
    session.whenHandled(
        number | notAFile, [this, number] { return filesOnlyIn(number); },
        [this, number] {
            const DocumentArea* window = findWindow(number);
            if (!window)
            {
                return; // its last tab was closed or moved meanwhile
            }
            std::vector<uint64_t> tabs;
            for (uint64_t pane : window->layout.panes())
            {
                std::ranges::transform(findPane(pane)->tabs, std::back_inserter(tabs),
                                       [](const auto& t) { return t->number; });
            }
            for (uint64_t tab : tabs)
            {
                removeTab(tab);
            }
        });
}

void Workspace::mergeIntoMain(uint64_t number)
{
    if (number == mainWindow())
    {
        return;
    }
    while (findWindow(number))
    {
        uint64_t tab = focusedPane(number).tabs.front()->number;
        moveTabTo(tab, mainFilePane().number, SIZE_MAX);
    }
}

// --- Panes ----------------------------------------------------------------------

Pane* Workspace::findPane(uint64_t number) const
{
    auto found = std::ranges::find_if(paneList, [&](const auto& p) { return p->number == number; });
    return found != paneList.end() ? found->get() : nullptr;
}

Pane* Workspace::paneOf(uint64_t tab) const
{
    auto found = std::ranges::find_if(paneList, [&](const auto& p) { return p->find(tab) != nullptr; });
    return found != paneList.end() ? found->get() : nullptr;
}

Pane& Workspace::focusedPane() const
{
    return *findPane(recentPanes.front());
}

Pane& Workspace::focusedPane(uint64_t window) const
{
    std::vector<uint64_t> inWindow = layout(window).panes();
    return *findPane(
        *std::ranges::find_if(recentPanes, [&](uint64_t pane) { return std::ranges::contains(inWindow, pane); }));
}

Pane& Workspace::mainFilePane() const
{
    std::vector<uint64_t> inMain = layout(mainWindow()).panes();
    return *findPane(*std::ranges::find_if(recentPanes, [&](uint64_t pane) {
        return std::ranges::contains(inMain, pane) && !findPane(pane)->hasOnlyPanels();
    }));
}

Tab* Workspace::fileTab() const
{
    Tab* active = activeTab();
    if (!active || active->view())
    {
        return active;
    }
    if (const Pane* pane = paneOf(lastFileTab))
    {
        return pane->find(lastFileTab);
    }
    // It's closed, or none was: the most recent one there is, then.
    for (uint64_t number : recentPanes)
    {
        const Pane& pane = *findPane(number);
        for (uint64_t recent : pane.recent)
        {
            if (Tab* tab = pane.find(recent); tab->view())
            {
                return tab;
            }
        }
    }
    return nullptr;
}

void Workspace::setFocused(uint64_t pane)
{
    if (pane != recentPanes.front())
    {
        finishSwitch(); // in the pane that's being left
        moveToFront(recentPanes, pane);
    }
}

void Workspace::focusPane(uint64_t number)
{
    if (number != recentPanes.front() && findPane(number))
    {
        setFocused(number);
        notify();
    }
}

Pane* Workspace::neighbor(Side side) const
{
    uint64_t focused = recentPanes.front();
    std::vector<uint64_t> touching = windowOf(focused).layout.neighbors(focused, side);
    auto found = std::ranges::find_if(recentPanes, [&](uint64_t p) { return std::ranges::contains(touching, p); });
    return found != recentPanes.end() ? findPane(*found) : nullptr;
}

void Workspace::focusSide(Side side)
{
    if (Pane* pane = neighbor(side))
    {
        focusPane(pane->number);
    }
}

Pane& Workspace::addPane(uint64_t beside, Side side)
{
    uint64_t number = ++lastNumber;
    windowOf(beside).layout.split(beside, side, number);
    return addPaneWithNumber(number);
}

Pane& Workspace::addPaneWithNumber(uint64_t number)
{
    recentPanes.push_back(number);
    paneList.push_back(std::make_unique<Pane>());
    paneList.back()->number = number;
    return *paneList.back();
}

void Workspace::split(Side side)
{
    Tab* tab = activeTab();
    if (const FileView* view = tab ? tab->view() : nullptr)
    {
        Pane& pane = addPane(recentPanes.front(), side);
        append(pane, std::unique_ptr<Tab>(new Tab{++lastNumber, FileView{view->file, TextState(view->state)}}));
        setFocused(pane.number);
        notify();
    }
}

void Workspace::moveDivider(uint64_t window, const PaneLayout::DividerPlace& divider, float before,
                            PaneLayout::Units units)
{
    auto found = std::ranges::find_if(windowList, [&](const auto& w) { return w->number == window; });
    (*found)->layout.moveDivider(divider, before, units);
}

void Workspace::evenOut(uint64_t window, PaneLayout::Divider divider)
{
    auto found = std::ranges::find_if(windowList, [&](const auto& w) { return w->number == window; });
    (*found)->layout.evenOut(divider);
}

// --- Tabs -----------------------------------------------------------------------

void Workspace::append(Pane& pane, std::unique_ptr<Tab> tab)
{
    pane.recent.push_back(tab->number);
    if (pane.active == 0)
    {
        pane.active = tab->number;
    }
    pane.tabs.push_back(std::move(tab));
}

Tab* Workspace::findTab(uint64_t number) const
{
    const Pane* pane = paneOf(number);
    return pane ? pane->find(number) : nullptr;
}

void Workspace::activate(uint64_t tab)
{
    if (Pane* pane = paneOf(tab))
    {
        setFocused(pane->number);
        pane->active = tab;
        finishSwitch();
        notify();
    }
}

void Workspace::switchRecent(bool forward)
{
    Pane& pane = focusedPane();
    if (pane.recent.size() < 2)
    {
        return;
    }
    size_t at = static_cast<size_t>(std::ranges::find(pane.recent, pane.active) - pane.recent.begin());
    size_t step = forward ? 1 : pane.recent.size() - 1;
    pane.active = pane.recent[(at + step) % pane.recent.size()];
    notify();
}

void Workspace::finishSwitch()
{
    Pane& pane = focusedPane();
    moveToFront(pane.recent, pane.active);
}

std::unique_ptr<Tab> Workspace::takeOut(Pane& pane, uint64_t tab)
{
    auto found = std::ranges::find_if(pane.tabs, [&](const auto& t) { return t->number == tab; });
    std::unique_ptr<Tab> taken = std::move(*found);
    pane.tabs.erase(found);
    std::erase(pane.recent, tab);
    if (pane.active == tab)
    {
        pane.active = pane.recent.empty() ? 0 : pane.recent.front();
    }
    return taken;
}

void Workspace::closePane(uint64_t number, bool keepPlace)
{
    DocumentArea& window = windowOf(number);
    if (window.layout.panes().size() == 1)
    {
        std::erase_if(windowList, [&](const auto& w) { return w.get() == &window; });
    }
    else
    {
        keepPlace ? window.layout.hide(number) : window.layout.remove(number);
    }
    bool wasFocused = recentPanes.front() == number;
    std::erase(recentPanes, number);
    std::erase_if(paneList, [&](const auto& p) { return p->number == number; });
    if (wasFocused)
    {
        // The one before gets the focus. Not a panel: that's only for when
        // it's asked for.
        auto files = std::ranges::find_if(recentPanes, [&](uint64_t p) { return !findPane(p)->hasOnlyPanels(); });
        if (files != recentPanes.end())
        {
            moveToFront(recentPanes, *files);
        }
    }
}

void Workspace::tidy()
{
    std::vector<uint64_t> inMain = layout(mainWindow()).panes();
    std::vector<uint64_t> empty;
    bool hasFiles = false; // in the main window
    for (const std::unique_ptr<Pane>& pane : paneList)
    {
        if (pane->tabs.empty())
        {
            empty.push_back(pane->number);
        }
        else if (std::ranges::contains(inMain, pane->number))
        {
            hasFiles |= !pane->hasOnlyPanels();
        }
    }
    for (uint64_t pane : empty)
    {
        if (!hasFiles && std::ranges::contains(inMain, pane))
        {
            hasFiles = true; // this one is kept for them
            continue;
        }
        closePane(pane, false);
    }
    if (!hasFiles)
    {
        addPane(focusedPane(mainWindow()).number, Side::Right);
    }
    for (const std::unique_ptr<Pane>& pane : paneList)
    {
        windowOf(pane->number).layout.setFixed(pane->number, pane->hasOnlyPanels());
    }
}

void Workspace::moveTab(Side side)
{
    finishSwitch();
    Pane& from = focusedPane();
    Pane* to = neighbor(side);
    if (!from.activeTab() || (!to && from.tabs.size() == 1))
    {
        return; // a new pane for the only tab would look just like this one
    }
    if (!to)
    {
        to = &addPane(from.number, side);
    }
    uint64_t tab = from.active;
    append(*to, takeOut(from, tab));
    tidy();
    activate(tab);
}

void Workspace::moveTabToNewWindow(uint64_t tab)
{
    Pane* from = paneOf(tab);
    if (!from)
    {
        return; // closed in the meantime
    }
    const DocumentArea& window = windowOf(from->number);
    if (window.number != mainWindow() && from->tabs.size() == 1 && window.layout.panes().size() == 1)
    {
        return; // the new window would look just like this one
    }
    finishSwitch();
    uint64_t pane = ++lastNumber;
    windowList.push_back(std::make_unique<DocumentArea>(++lastNumber, PaneLayout(pane)));
    append(addPaneWithNumber(pane), takeOut(*from, tab));
    tidy();
    activate(tab);
}

void Workspace::moveTabToNextWindow()
{
    finishSwitch();
    Pane& from = focusedPane();
    if (!from.activeTab() || windowList.size() < 2)
    {
        return;
    }
    uint64_t window = focusedWindow();
    auto at = std::ranges::find_if(windowList, [&](const auto& w) { return w->number == window; });
    const DocumentArea& next = at + 1 != windowList.end() ? **(at + 1) : *windowList.front();
    uint64_t tab = from.active;
    append(focusedPane(next.number), takeOut(from, tab));
    tidy();
    activate(tab);
}

void Workspace::moveTabTo(uint64_t tab, uint64_t pane, size_t index)
{
    Pane* from = paneOf(tab);
    Pane* to = findPane(pane);
    if (!from || !to)
    {
        return; // closed in the meantime
    }
    finishSwitch();
    std::ptrdiff_t place = static_cast<std::ptrdiff_t>(std::min(index, to->tabs.size()));
    if (from == to)
    {
        auto at = std::ranges::find_if(to->tabs, [&](const auto& t) { return t->number == tab; });
        auto target = to->tabs.begin() + place;
        // Everything between the two moves over by one.
        at < target ? std::rotate(at, at + 1, target) : std::rotate(target, at, at + 1);
    }
    else
    {
        append(*to, takeOut(*from, tab));
        std::rotate(to->tabs.begin() + place, to->tabs.end() - 1, to->tabs.end()); // from last to its place
        tidy();
    }
    activate(tab);
}

void Workspace::moveTabBeside(uint64_t tab, uint64_t pane, Side side)
{
    Pane* from = paneOf(tab);
    if (!from || !findPane(pane) || (from->number == pane && from->tabs.size() == 1))
    {
        return; // the last: a new pane for the only tab would look just like this one
    }
    if (findPane(pane)->tabs.empty() && from->find(tab)->view())
    {
        moveTabTo(tab, pane, 0); // the empty main window: nothing to be beside
        return;
    }
    finishSwitch();
    Pane& to = addPane(pane, side);
    append(to, takeOut(*from, tab));
    tidy();
    activate(tab);
}

void Workspace::closeTab(uint64_t tab)
{
    Pane* pane = paneOf(tab);
    if (!pane)
    {
        return;
    }
    const FileView* view = pane->find(tab)->view();
    if (!view)
    {
        removeTab(tab);
        return;
    }
    const FileSession::File* file = &view->file;
    std::ptrdiff_t others = -1;
    for (const std::unique_ptr<Pane>& each : paneList)
    {
        others += std::ranges::count_if(each->tabs, [&](const auto& t) { return t->view() && &t->view()->file == file; });
    }
    if (others > 0)
    {
        removeTab(tab);
    }
    else
    {
        session.whenHandled(file->number, [this, tab] { removeTab(tab); });
    }
}

void Workspace::closeAllFiles()
{
    session.cancelOpenAll();
    removeTabsOf([](const FileSession::File&) { return true; });
}

void Workspace::closeDeleted(const std::filesystem::path& path)
{
    removeTabsOf([&](const FileSession::File& file) {
        return isWithin(file.buffer.path(), path) && !file.buffer.modified();
    });
}

void Workspace::removeTabsOf(const std::function<bool(const FileSession::File&)>& which)
{
    std::vector<uint64_t> tabs;
    for (const std::unique_ptr<Pane>& pane : paneList)
    {
        for (const std::unique_ptr<Tab>& tab : pane->tabs)
        {
            if (tab->view() && which(tab->view()->file))
            {
                tabs.push_back(tab->number);
            }
        }
    }
    for (uint64_t tab : tabs)
    {
        removeTab(tab);
    }
}

void Workspace::removeTab(uint64_t tab)
{
    Pane* pane = paneOf(tab);
    if (!pane)
    {
        return; // closed already
    }
    auto at = std::ranges::find_if(pane->tabs, [&](const auto& t) { return t->number == tab; });
    size_t index = static_cast<size_t>(at - pane->tabs.begin());
    std::unique_ptr<Tab> removed = takeOut(*pane, tab);
    if (const PanelKind* panel = removed->panel())
    {
        panelPlaces[*panel] = {pane->number, index};
        if (pane->tabs.empty())
        {
            closePane(pane->number, true);
        }
    }
    tidy();
    notify(); // while it still exists, so that views can let go of it
    if (removed->panel())
    {
        return;
    }
    FileSession::File& file = removed->view()->file;
    removed.reset();
    // Another tab may have been opened on it while a save was running.
    bool open = std::ranges::any_of(paneList, [&](const auto& p) {
        return std::ranges::any_of(p->tabs, [&](const auto& t) { return t->view() && &t->view()->file == &file; });
    });
    if (!open)
    {
        session.close(file.number);
    }
}

// --- Panels ---------------------------------------------------------------------

Tab* Workspace::findPanel(PanelKind panel) const
{
    for (const std::unique_ptr<Pane>& pane : paneList)
    {
        for (const std::unique_ptr<Tab>& tab : pane->tabs)
        {
            if (tab->panel() && *tab->panel() == panel)
            {
                return tab.get();
            }
        }
    }
    return nullptr;
}

// The Problems and the References panel start across the bottom, the others at the left.
static bool startsAtLeft(PanelKind panel)
{
    return panel != PanelKind::Problems && panel != PanelKind::References;
}

// After the tab of another panel that starts on the same side, or where one was
// that's hidden now.
PanelPlace Workspace::placeBesidePanels(PanelKind panel) const
{
    auto isBeside = [&](PanelKind other) { return startsAtLeft(other) == startsAtLeft(panel); };
    for (const std::unique_ptr<Pane>& pane : paneList)
    {
        if (std::ranges::any_of(pane->tabs, [&](const auto& tab) { return tab->panel() && isBeside(*tab->panel()); }))
        {
            return {pane->number, pane->tabs.size()};
        }
    }
    auto hidden = std::ranges::find_if(panelPlaces, [&](const auto& item) { return isBeside(item.first); });
    return hidden != panelPlaces.end() ? PanelPlace{hidden->second.pane, SIZE_MAX} : PanelPlace{};
}

void Workspace::showPanel(PanelKind panel)
{
    if (const Tab* shown = findPanel(panel))
    {
        Pane& pane = *paneOf(shown->number); // maybe behind another tab
        pane.active = shown->number;
        moveToFront(pane.recent, pane.active);
        notify();
        return;
    }
    if (!panelPlaces.contains(panel))
    {
        panelPlaces[panel] = placeBesidePanels(panel);
    }
    PanelPlace place = panelPlaces[panel];
    Pane* pane = findPane(place.pane);
    if (!pane || pane->tabs.empty()) // an empty one is for files
    {
        // It had one to itself, which its window's layout may still know.
        bool known = std::ranges::any_of(windowList, [&](const auto& w) { return w->layout.show(place.pane); });
        if (!known)
        {
            place.pane = ++lastNumber;
            windowList.front()->layout.addAtEdge(startsAtLeft(panel) ? Side::Left : Side::Down, place.pane, true);
        }
        pane = &addPaneWithNumber(place.pane);
    }
    if (pane == &focusedPane())
    {
        finishSwitch();
    }
    std::unique_ptr<Tab> tab(new Tab{++lastNumber, panel});
    pane->active = tab->number;
    pane->recent.insert(pane->recent.begin(), tab->number);
    pane->tabs.insert(pane->tabs.begin() + static_cast<std::ptrdiff_t>(std::min(place.index, pane->tabs.size())),
                      std::move(tab));
    tidy();
    notify();
}

void Workspace::hidePanel(PanelKind panel)
{
    if (const Tab* tab = findPanel(panel))
    {
        removeTab(tab->number);
    }
}

void Workspace::togglePanel(PanelKind panel)
{
    const Tab* tab = findPanel(panel);
    tab && paneOf(tab->number)->active == tab->number ? hidePanel(panel) : showPanel(panel);
}

void Workspace::focusPanel(PanelKind panel)
{
    if (!findPanel(panel))
    {
        showPanel(panel);
    }
    activate(findPanel(panel)->number);
}

void Workspace::focusFiles()
{
    if (const Tab* tab = fileTab())
    {
        activate(tab->number);
    }
    else
    {
        focusPane(mainFilePane().number);
    }
}

// --- Remembering it ---------------------------------------------------------------

namespace {

SavedTab savedTab(const Tab& tab)
{
    SavedTab saved;
    const FileView* view = tab.view();
    if (!view)
    {
        saved.panel = *tab.panel();
        return saved;
    }
    const Buffer& buffer = view->file.buffer;
    auto placeOf = [&](size_t offset) { return TextPlace{buffer.text().lineOf(offset), buffer.columnOf(offset)}; };
    saved.file = buffer.path();
    saved.caret = placeOf(view->state.primaryCursor().head);
    saved.anchor = placeOf(view->state.primaryCursor().anchor);
    saved.scroll = view->state.scroll;
    saved.readOnly = buffer.isReadOnly();
    return saved;
}

// The file may be another one now, so the place may not be there.
size_t offsetOf(const Buffer& buffer, TextPlace place)
{
    size_t line = std::min(place.line, buffer.text().lineCount() - 1);
    return buffer.offsetAtColumn(line, static_cast<double>(place.column));
}

void renumber(PaneLayout::Node& node, const std::function<uint64_t(uint64_t)>& numberOf)
{
    if (node.children.empty())
    {
        node.number = node.number == 0 ? 0 : numberOf(node.number);
    }
    for (PaneLayout::Node& child : node.children)
    {
        renumber(child, numberOf);
    }
}

} // namespace

void Workspace::setWindowSize(uint64_t number, const WindowSize& size)
{
    auto window = std::ranges::find_if(windowList, [&](const auto& w) { return w->number == number; });
    if (window != windowList.end())
    {
        (*window)->size = size;
    }
}

SavedSession Workspace::saved() const
{
    SavedSession saved;
    for (const std::unique_ptr<DocumentArea>& window : windowList)
    {
        saved.windows.push_back({.layout = window->layout.tree(), .size = window->size});
    }
    for (const std::unique_ptr<Pane>& pane : paneList)
    {
        SavedPane& savedPane = saved.panes.emplace_back();
        savedPane.number = pane->number;
        auto indexOf = [&](uint64_t number) {
            return static_cast<size_t>(
                std::ranges::find_if(pane->tabs, [&](const auto& t) { return t->number == number; }) -
                pane->tabs.begin());
        };
        std::ranges::transform(pane->tabs, std::back_inserter(savedPane.tabs),
                               [](const auto& tab) { return savedTab(*tab); });
        std::ranges::transform(pane->recent, std::back_inserter(savedPane.recent), indexOf);
        savedPane.active = indexOf(pane->active);
    }
    saved.recentPanes = recentPanes;
    std::ranges::copy_if(panelPlaces, std::inserter(saved.panelPlaces, saved.panelPlaces.end()),
                         [&](const auto& item) { return !findPanel(item.first); });
    return saved;
}

void Workspace::restore(std::optional<SavedSession> saved, std::vector<Unsaved> unsaved, std::function<void()> done)
{
    std::vector<FileSession::ToOpen> files;
    auto indexOf = [&](const std::filesystem::path& path) {
        return static_cast<size_t>(std::ranges::find(files, path, &FileSession::ToOpen::path) - files.begin());
    };
    auto add = [&](const std::filesystem::path& path) -> FileSession::ToOpen& {
        size_t index = indexOf(path);
        return index < files.size() ? files[index] : files.emplace_back(path);
    };
    for (const SavedPane& pane : saved ? saved->panes : std::vector<SavedPane>())
    {
        for (const SavedTab& tab : pane.tabs)
        {
            if (!tab.panel && !tab.file.empty())
            {
                add(tab.file).readOnly = tab.readOnly;
            }
        }
    }
    for (Unsaved& each : unsaved)
    {
        add(each.file).readUnsaved = std::move(each.read);
    }
    std::vector<std::filesystem::path> paths;
    std::ranges::transform(files, std::back_inserter(paths), &FileSession::ToOpen::path);
    session.openAll(std::move(files), [this, saved = std::move(saved), paths = std::move(paths),
                                       done = std::move(done)](std::span<const uint64_t> numbers) {
        std::map<std::filesystem::path, uint64_t> opened;
        for (size_t i = 0; i < paths.size(); ++i)
        {
            opened[paths[i]] = numbers[i];
        }
        if (saved)
        {
            arrange(*saved, opened);
        }
        // Files with unsaved text that the session doesn't know.
        for (const auto& [path, number] : opened)
        {
            bool hasTab = std::ranges::any_of(paneList, [&](const auto& pane) {
                return std::ranges::any_of(pane->tabs, [&](const auto& tab) {
                    return tab->view() && tab->view()->file.number == number;
                });
            });
            if (number != 0 && !hasTab)
            {
                fileOpened(number);
            }
        }
        done();
    });
}

void Workspace::arrange(const SavedSession& saved, const std::map<std::filesystem::path, uint64_t>& files)
{
    finishSwitch();
    const Tab* active = activeTab();
    uint64_t inFront = active && active->view() ? active->view()->file.number : 0;
    // Kept until the host has been told, so that views can let go.
    std::vector<std::unique_ptr<Pane>> before = std::exchange(paneList, {});
    recentPanes.clear();
    panelPlaces.clear();
    windowList.resize(1); // the main one stays the same window

    // The windows, and an empty pane for each visible place.
    std::map<uint64_t, uint64_t> numbers; // of the panes: saved to new
    bool isMain = true;
    for (const SavedWindow& window : saved.windows)
    {
        PaneLayout::Node tree = window.layout;
        renumber(tree, [&](uint64_t old) {
            bool isNew = !numbers.contains(old);
            return isNew ? numbers[old] = ++lastNumber : 0; // one that's there twice is left out
        });
        std::optional<PaneLayout> layout = PaneLayout::fromTree(std::move(tree));
        if (isMain)
        {
            windowList.front()->layout = layout ? std::move(*layout) : PaneLayout(++lastNumber);
        }
        else if (layout)
        {
            windowList.push_back(std::make_unique<DocumentArea>(++lastNumber, std::move(*layout), window.size));
        }
        isMain = false;
    }
    if (isMain)
    {
        windowList.front()->layout = PaneLayout(++lastNumber);
    }
    for (const std::unique_ptr<DocumentArea>& window : windowList)
    {
        for (uint64_t pane : window->layout.panes())
        {
            addPaneWithNumber(pane);
        }
    }

    // Their tabs.
    auto paneFor = [&](uint64_t old) { return numbers.contains(old) ? findPane(numbers[old]) : nullptr; };
    for (const SavedPane& savedPane : saved.panes)
    {
        Pane* pane = paneFor(savedPane.number);
        if (!pane || !pane->tabs.empty())
        {
            continue;
        }
        std::vector<uint64_t> tabs; // each one's number, or 0
        for (const SavedTab& savedTab : savedPane.tabs)
        {
            std::unique_ptr<Tab> tab;
            if (savedTab.panel && !findPanel(*savedTab.panel))
            {
                tab.reset(new Tab{++lastNumber, *savedTab.panel});
            }
            else if (auto file = files.find(savedTab.file); !savedTab.panel && file != files.end() && file->second != 0)
            {
                tab = makeTab(*session.find(file->second));
                TextState& state = tab->view()->state;
                state.setSelection(offsetOf(state.buffer(), savedTab.anchor), offsetOf(state.buffer(), savedTab.caret));
                state.scroll = savedTab.scroll;
            }
            tabs.push_back(tab ? tab->number : 0);
            if (tab)
            {
                append(*pane, std::move(tab));
            }
        }
        auto numberAt = [&](size_t index) { return index < tabs.size() ? tabs[index] : 0; };
        for (size_t index : savedPane.recent | std::views::reverse)
        {
            moveToFront(pane->recent, numberAt(index));
        }
        pane->active = !pane->recent.empty() ? pane->recent.front() : 0;
        if (uint64_t number = numberAt(savedPane.active); number != 0)
        {
            pane->active = number;
            moveToFront(pane->recent, number);
        }
    }
    for (uint64_t old : saved.recentPanes | std::views::reverse)
    {
        if (const Pane* pane = paneFor(old))
        {
            moveToFront(recentPanes, pane->number);
        }
    }
    for (const auto& [panel, place] : saved.panelPlaces)
    {
        if (numbers.contains(place.pane))
        {
            panelPlaces[panel] = {numbers[place.pane], place.index};
        }
    }
    tidy();

    // What has been opened meanwhile. Its tabs are made anew, except for files
    // that have one again.
    for (const std::unique_ptr<Pane>& old : before)
    {
        for (const std::unique_ptr<Tab>& tab : old->tabs)
        {
            const FileView* view = tab->view();
            bool isShown = view && std::ranges::any_of(paneList, [&](const auto& pane) {
                return std::ranges::any_of(pane->tabs, [&](const auto& other) {
                    return other->view() && &other->view()->file == &view->file;
                });
            });
            if (view && !isShown)
            {
                append(mainFilePane(), std::unique_ptr<Tab>(new Tab{++lastNumber, *view}));
            }
        }
    }
    tidy();
    inFront != 0 ? showFile(inFront) : notify();
}

// --- Files ----------------------------------------------------------------------

std::unique_ptr<Tab> Workspace::makeTab(FileSession::File& file)
{
    return std::unique_ptr<Tab>(new Tab{++lastNumber, FileView{file, TextState(file.buffer)}});
}


void Workspace::fileOpened(uint64_t number)
{
    FileSession::File& file = *session.find(number);
    const Tab* active = activeTab();
    Pane& pane = active && active->panel() ? mainFilePane() : focusedPane();
    append(pane, makeTab(file));
    notify();
}

void Workspace::showFile(uint64_t number)
{
    // The focused pane is the first of the recent ones.
    for (uint64_t recentPane : recentPanes)
    {
        const Pane& pane = *findPane(recentPane);
        for (uint64_t tab : pane.recent)
        {
            const FileView* view = pane.find(tab)->view();
            if (view && view->file.number == number)
            {
                activate(tab);
                return;
            }
        }
    }
}

} // namespace osmium::editor
