#include "editor/Workspace.h"

#include <algorithm>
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

Workspace::Workspace(Host workspaceHost, size_t tabWidth)
    : host(std::move(workspaceHost)),
      session(
          {
              .runInBackground = [this](FileSession::Job job) { host.runInBackground(std::move(job)); },
              .askUnsaved = [this](const std::filesystem::path& path) { return host.askUnsaved(path); },
              .opened = [this](uint64_t file) { fileOpened(file); },
              .show = [this](uint64_t file) { showFile(file); },
              .saved = [this](const std::filesystem::path& path) { host.saved(path); },
              .changed = [this] { host.changed(); },
          },
          tabWidth),
      paneLayout(++lastNumber)
{
    paneList.push_back(std::make_unique<Pane>());
    paneList.back()->number = lastNumber;
    recentPanes = {lastNumber};
}

void Workspace::notify()
{
    host.changed();
    Tab* active = activeTab();
    if (uint64_t number = active ? active->number : 0; number != toldActive)
    {
        toldActive = number;
        host.activeChanged();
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
    std::vector<uint64_t> touching = paneLayout.neighbors(recentPanes.front(), side);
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
    paneLayout.split(beside, side, number);
    recentPanes.push_back(number);
    paneList.push_back(std::make_unique<Pane>());
    paneList.back()->number = number;
    return *paneList.back();
}

void Workspace::split(Side side)
{
    if (Tab* tab = activeTab())
    {
        Pane& pane = addPane(recentPanes.front(), side);
        append(pane, std::unique_ptr<Tab>(new Tab{++lastNumber, tab->file, TextState(tab->state)}));
        setFocused(pane.number);
        notify();
    }
}

void Workspace::moveDivider(PaneLayout::Divider divider, double fraction)
{
    paneLayout.moveDivider(divider, fraction);
}

void Workspace::evenOut(PaneLayout::Divider divider)
{
    paneLayout.evenOut(divider);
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
    if (pane.tabs.empty() && paneList.size() > 1)
    {
        uint64_t number = pane.number;
        paneLayout.remove(number);
        std::erase(recentPanes, number); // if it had the focus, the one before gets it
        std::erase_if(paneList, [&](const auto& p) { return p->number == number; });
    }
    return taken;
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
    finishSwitch();
    Pane& to = addPane(pane, side);
    append(to, takeOut(*from, tab));
    activate(tab);
}

void Workspace::closeTab(uint64_t tab)
{
    Pane* pane = paneOf(tab);
    if (!pane)
    {
        return;
    }
    const FileSession::File* file = &pane->find(tab)->file;
    std::ptrdiff_t others = -1;
    for (const std::unique_ptr<Pane>& each : paneList)
    {
        others += std::ranges::count_if(each->tabs, [&](const auto& t) { return &t->file == file; });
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

void Workspace::removeTab(uint64_t tab)
{
    Pane* pane = paneOf(tab);
    if (!pane)
    {
        return; // closed already
    }
    std::unique_ptr<Tab> removed = takeOut(*pane, tab);
    notify(); // while it still exists, so that views can let go of it
    FileSession::File& file = removed->file;
    removed.reset();
    // Another tab may have been opened on it while a save was running.
    bool open = std::ranges::any_of(paneList, [&](const auto& p) {
        return std::ranges::any_of(p->tabs, [&](const auto& t) { return &t->file == &file; });
    });
    if (!open)
    {
        session.close(file.number);
    }
}

// --- Files ----------------------------------------------------------------------

void Workspace::fileOpened(uint64_t number)
{
    FileSession::File& file = *session.find(number);
    append(focusedPane(), std::unique_ptr<Tab>(new Tab{++lastNumber, file, TextState(file.buffer)}));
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
            if (pane.find(tab)->file.number == number)
            {
                activate(tab);
                return;
            }
        }
    }
}

} // namespace osmium::editor
