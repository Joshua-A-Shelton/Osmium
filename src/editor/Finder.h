#pragma once

// Find and replace in a file (spec §10.6), for one pane: where the matches
// are in the text it shows, going from one to the next, and replacing them.
//
// Searching is done by a worker, on a snapshot. What the user asks for
// meanwhile (Enter, say) waits until the matches are there. When the text is
// edited, the matches move along at once, and are then looked for again.

#include "editor/TextState.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace osmium::editor {

// What to look for: the same in all panes and windows.
struct FindSettings
{
    buffer::SearchQuery query;
    std::string replacement;
};

class Finder : public std::enable_shared_from_this<Finder>, private TextWatcher
{
public:
    // A job runs on another thread and returns what to do with its result,
    // which then runs on the main thread.
    using Job = std::function<std::function<void()>()>;

    struct Host
    {
        std::function<void(Job)> runInBackground;
        std::function<void()> changed; // the matches: there's something new to see
        std::function<void()> moved;   // it moved the cursor or edited the text
        std::function<void(const std::string& message)> tell; // the user
    };

    enum class Step
    {
        Nearest, // the first match from where the user was before typing the query
        Next,
        Previous,
        Replace, // the current match, and on to the next
        ReplaceAll,
    };

    // The settings must outlive it. It must be in a shared_ptr.
    Finder(const FindSettings& settings, Host host);
    ~Finder() override;
    Finder(const Finder&) = delete;
    Finder& operator=(const Finder&) = delete;

    // What's searched; null for nothing. It must be let go of before it goes,
    // and if it stays, before this does.
    void setTextState(TextState* state);
    TextState* textState() const
    {
        return state;
    }
    // Whether the matches are to be seen: else it searches only for a step.
    void setShown(bool on);
    // The text or the settings may have changed: searches again if so.
    void update();
    // Does it now, or as soon as the matches are known.
    void request(Step step);

    // Only within this part of the text; with nothing, in all of it.
    void setLimit(std::optional<TextRange> range);
    const std::optional<TextRange>& limit() const
    {
        return within;
    }

    // --- What there is to see ---
    // None unless they're shown.
    std::span<const TextRange> matches() const
    {
        return shown ? std::span<const TextRange>(found) : std::span<const TextRange>();
    }
    // The match that's selected, by its place among them.
    std::optional<size_t> current() const;
    // Whether the matches are those for the text and settings as they are.
    bool isReady() const;
    bool isCut() const // there are more
    {
        return cut;
    }

private:
    void replaced(size_t offset, size_t removed, size_t inserted) override; // as TextWatcher
    void startSearch();
    void runSteps();
    void run(Step step);
    void select(const TextRange& match);
    void goToNearest();

    const FindSettings& settings;
    Host host;
    TextState* state = nullptr;
    bool shown = false;

    std::vector<TextRange> found;
    bool cut = false;
    // What they were found for. Nothing if they never were.
    struct Searched
    {
        buffer::SearchQuery query;
        uint64_t version;
    };
    std::optional<Searched> searched;
    size_t editsSince = 0;
    std::optional<TextRange> within;

    // The search that's under way: set, it gives up. Null if there's none.
    std::shared_ptr<std::atomic<bool>> cancelSearch;
    buffer::SearchQuery searchingFor;
    std::deque<Step> steps; // that wait for it

    // Where the user was, and the selection it was left for: while that's
    // still there, typing goes on from the same place.
    size_t origin = 0;
    std::optional<TextRange> placed;
};

} // namespace osmium::editor
