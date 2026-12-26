#include "editor/Finder.h"

#include "core/Error.h"

#include <algorithm>
#include <format>
#include <utility>

namespace osmium::editor {

namespace {

// Moving the matches along takes a moment for each edit. After this many it's
// not worth it: they come back with the next search.
constexpr size_t mostEdits = 100;

} // namespace

Finder::Finder(const FindSettings& findSettings, Host finderHost) : settings(findSettings), host(std::move(finderHost))
{
}

Finder::~Finder()
{
    if (cancelSearch)
    {
        *cancelSearch = true;
    }
}

void Finder::setTextState(TextState* newState)
{
    if (newState == state)
    {
        return;
    }
    if (state)
    {
        state->unwatch(*this);
    }
    state = newState;
    if (state)
    {
        state->watch(*this);
    }
    if (cancelSearch)
    {
        *std::exchange(cancelSearch, nullptr) = true;
    }
    found.clear();
    searched.reset();
    within.reset();
    steps.clear();
    placed.reset();
}

void Finder::setShown(bool on)
{
    shown = on;
    if (!on)
    {
        within.reset();
        searched.reset();
        found = {}; // and its memory
        placed.reset();
    }
    update();
}

void Finder::setLimit(std::optional<TextRange> range)
{
    within = range;
    searched.reset();
    if (cancelSearch)
    {
        *std::exchange(cancelSearch, nullptr) = true;
    }
    update();
}

// --- Searching --------------------------------------------------------------------

bool Finder::isReady() const
{
    return state && searched && searched->query == settings.query && searched->version == state->buffer().version();
}

void Finder::update()
{
    if (!state)
    {
        return;
    }
    if (settings.query.text.empty() && !isReady())
    {
        // There's nothing to look for: that needs no worker.
        found.clear();
        cut = false;
        searched = {settings.query, state->buffer().version()};
        host.changed();
    }
    if (isReady())
    {
        runSteps();
        return;
    }
    if (cancelSearch && searchingFor != settings.query)
    {
        *std::exchange(cancelSearch, nullptr) = true;
    }
    // One for an earlier version of the text may go on: otherwise nothing
    // would ever be found in a large file while the user types.
    if (!cancelSearch && (shown || !steps.empty()))
    {
        startSearch();
    }
}

void Finder::startSearch()
{
    cancelSearch = std::make_shared<std::atomic<bool>>(false);
    searchingFor = settings.query;
    const Buffer& text = state->buffer();
    TextRange range = within.value_or(TextRange{0, text.text().size()});
    host.runInBackground([self = weak_from_this(), snapshot = text.text(), version = text.version(), range,
                          query = settings.query, cancelled = cancelSearch]() -> std::function<void()> {
        buffer::SearchResult result = buffer::findAll(snapshot, query, range, *cancelled);
        return [self, version, query, cancelled, result = std::move(result)] {
            std::shared_ptr<Finder> finder = self.lock();
            if (!finder || *cancelled)
            {
                return;
            }
            finder->cancelSearch = nullptr;
            if (version == finder->state->buffer().version())
            {
                finder->found = result.matches;
                finder->cut = result.isCut;
                finder->searched = {query, version};
                finder->editsSince = 0;
                finder->host.changed();
            }
            finder->update(); // the steps, or searches again
        };
    });
}

void Finder::replaced(size_t offset, size_t removed, size_t inserted)
{
    auto moved = [&](size_t position) { return position - removed + inserted; };
    if (within)
    {
        // What's typed at either end of it belongs to it.
        size_t end = offset + removed;
        within->start = within->start >= end && within->start > offset ? moved(within->start)
                                                                      : std::min(within->start, offset);
        within->end = within->end >= end ? moved(within->end) : std::min(within->end, offset + inserted);
        within->end = std::max(within->start, within->end);
    }
    if (!shown || ++editsSince > mostEdits)
    {
        found.clear();
        return;
    }
    // Those that touch what was replaced are gone, and the ones after it move.
    auto first = std::ranges::find_if(found, [&](const TextRange& match) { return match.end > offset; });
    auto after = std::find_if(first, found.end(), [&](const TextRange& match) { return match.start >= offset + removed; });
    for (auto match = after; match != found.end(); ++match)
    {
        *match = {moved(match->start), moved(match->end)};
    }
    found.erase(first, after);
}

// --- Steps ------------------------------------------------------------------------

std::optional<size_t> Finder::current() const
{
    if (!state)
    {
        return std::nullopt;
    }
    const Cursor& cursor = state->primaryCursor();
    auto match = std::ranges::lower_bound(found, cursor.start(), {}, &TextRange::start);
    bool isCurrent = match != found.end() && *match == TextRange{cursor.start(), cursor.end()};
    return isCurrent ? std::optional(static_cast<size_t>(match - found.begin())) : std::nullopt;
}

void Finder::request(Step step)
{
    if (step == Step::Nearest)
    {
        steps.clear(); // the ones before were for another query
    }
    steps.push_back(step);
    update();
}

void Finder::runSteps()
{
    // A step may edit the text: then the others wait again.
    while (isReady() && !steps.empty())
    {
        Step step = steps.front();
        steps.pop_front();
        run(step);
    }
    if (state && !isReady())
    {
        update();
    }
}

void Finder::select(const TextRange& match)
{
    state->setSelection(match.start, match.end);
    placed = match;
    host.moved();
}

void Finder::goToNearest()
{
    const Cursor& cursor = state->primaryCursor();
    if (!placed || *placed != TextRange{cursor.start(), cursor.end()})
    {
        origin = cursor.start(); // the user has been somewhere else since
        placed.reset();
    }
    if (!found.empty())
    {
        auto match = std::ranges::lower_bound(found, origin, {}, &TextRange::start);
        select(match != found.end() ? *match : found.front());
    }
    else if (placed)
    {
        select({origin, origin}); // back to where it began
    }
}

void Finder::run(Step step)
{
    if (step == Step::Nearest)
    {
        goToNearest();
        return;
    }
    if (found.empty())
    {
        if (std::string problem = buffer::QueryCheck().problem(settings.query); !problem.empty())
        {
            host.tell(sentence(std::move(problem)));
        }
        else if (!settings.query.text.empty())
        {
            host.tell(std::format("'{}' isn't here", settings.query.text));
        }
        return;
    }
    if (state->buffer().isReadOnly() && (step == Step::Replace || step == Step::ReplaceAll))
    {
        host.tell("This file is read-only");
        return;
    }
    std::optional<size_t> at = current();
    size_t start = state->primaryCursor().start();
    state->jump = step == Step::Next || step == Step::Previous ? Jump::IfFar : state->jump;
    switch (step)
    {
    case Step::Nearest:
        break;
    case Step::Next:
    {
        size_t next = at ? *at + 1
                         : static_cast<size_t>(std::ranges::lower_bound(found, start, {}, &TextRange::start) -
                                               found.begin());
        select(found[next % found.size()]);
        origin = state->primaryCursor().start();
        break;
    }
    case Step::Previous:
    {
        size_t next = static_cast<size_t>(std::ranges::lower_bound(found, start, {}, &TextRange::start) - found.begin());
        select(found[(next + found.size() - 1) % found.size()]);
        origin = state->primaryCursor().start();
        break;
    }
    case Step::Replace:
        if (at)
        {
            const TextRange match = found[*at];
            size_t after = state->buffer().text().size() - match.end;
            state->replaceAll({&match, 1}, buffer::Replacer(settings.query, settings.replacement));
            state->setCursor(state->buffer().text().size() - after, false); // so that the next one is after it
        }
        steps.push_front(Step::Next);
        host.moved();
        break;
    case Step::ReplaceAll:
    {
        std::vector<TextRange> all = std::exchange(found, {});
        bool wasCut = cut;
        state->replaceAll(all, buffer::Replacer(settings.query, settings.replacement));
        host.moved();
        host.tell(wasCut ? std::format("Replaced the first {}. There are more", all.size())
                         : std::format("Replaced {}", all.size()));
        break;
    }
    }
}

} // namespace osmium::editor
