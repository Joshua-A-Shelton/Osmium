#include "editor/PlaceHistory.h"

#include <algorithm>
#include <utility>

namespace osmium::editor {

namespace {

constexpr size_t mostPlaces = 100;
constexpr size_t farLines = 10; // more than that is far

} // namespace

PlaceHistory::PlaceHistory(const Workspace& shownWorkspace) : workspace(shownWorkspace)
{
}

std::optional<PlaceHistory::Place> PlaceHistory::now() const
{
    const Tab* tab = workspace.fileTab();
    if (!tab)
    {
        return std::nullopt;
    }
    auto pane = std::ranges::find_if(workspace.panes(), [&](const auto& p) { return p->find(tab->number) != nullptr; });
    FileSession::File& file = tab->view()->file;
    return Place{(*pane)->number, file.number, file.buffer.path(), file.buffer.isReadOnly(),
                 file.places.mark(tab->view()->state.primaryCursor().head)};
}

bool PlaceHistory::isSame(const Place& a, const Place& b) const
{
    return (a.file == b.file || a.path == b.path) && *a.offset == *b.offset;
}

void PlaceHistory::add(std::vector<Place>& places, Place place)
{
    places.push_back(std::move(place));
    if (places.size() > mostPlaces)
    {
        places.erase(places.begin());
    }
}

void PlaceHistory::update()
{
    Tab* tab = workspace.fileTab();
    if (!tab)
    {
        return;
    }
    FileView& view = *tab->view();
    Jump jump = std::exchange(view.state.jump, Jump::No);
    bool isThere = expected && *expected == view.file.buffer.path();
    if (jump == Jump::No && (isThere || isGoing))
    {
        return; // it isn't at the place yet
    }
    bool wasGoing = false;
    if (jump != Jump::No) // it is, or the user went elsewhere meanwhile
    {
        wasGoing = std::exchange(isGoing, false) && isThere;
        expected.reset();
    }
    std::optional<Place> current = now();
    if (!wasGoing && here && !isSame(*here, *current))
    {
        const buffer::Rope& text = view.file.buffer.text();
        auto isFar = [&] {
            size_t from = text.lineOf(std::min(*here->offset, text.size()));
            size_t to = text.lineOf(*current->offset);
            return std::max(from, to) - std::min(from, to) > farLines;
        };
        if (here->file != current->file || jump == Jump::Yes || (jump == Jump::IfFar && isFar()))
        {
            ahead.clear();
            if (behind.empty() || !isSame(behind.back(), *here))
            {
                add(behind, std::move(*here));
            }
        }
    }
    here = std::move(current);
}

void PlaceHistory::expect(const std::filesystem::path& file)
{
    expected = file;
}

void PlaceHistory::clear()
{
    here.reset();
    behind.clear();
    ahead.clear();
    expected.reset();
    isGoing = false;
}

std::optional<PlaceHistory::Place> PlaceHistory::go(bool forward)
{
    std::vector<Place>& from = forward ? ahead : behind;
    std::optional<Place> current = now();
    while (!from.empty() && current && isSame(from.back(), *current))
    {
        from.pop_back();
    }
    if (from.empty())
    {
        return std::nullopt;
    }
    Place place = std::move(from.back());
    from.pop_back();
    if (current)
    {
        add(forward ? behind : ahead, std::move(*current));
    }
    isGoing = true;
    expected = place.path;
    return place;
}

} // namespace osmium::editor
