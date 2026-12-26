#pragma once

// The completion list of one pane (spec §8.1): when it opens, what it lists,
// and what accepting one of it does to the text. The language server says what
// fits, and in which order; it's asked again for each letter. Until it has
// answered, what it said before stays, less what doesn't fit any more.
//
// GPU-free, so it's unit tested; TextView draws it.

#include "editor/Highlighter.h"
#include "editor/Suggestion.h"
#include "editor/TextState.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace osmium::editor {

class Completion
{
public:
    struct Host
    {
        // As LanguageServers has them.
        std::function<uint64_t(const Buffer&, size_t offset, std::function<void(std::vector<Suggestion>)>)> ask;
        std::function<void(uint64_t question)> cancel;
        std::function<std::string(const Buffer&)> starters;
        std::function<void()> changed; // it's to be drawn again
        std::function<void(const std::string& message)> tell; // the user
    };
    explicit Completion(Host host);
    Completion(const Completion&) = delete; // answers refer to it
    Completion& operator=(const Completion&) = delete;

    // The text it's for; null for none. Both must be let go of before they go.
    void setText(TextState* state, Highlighter* highlighter);

    // Something was typed: it may open.
    void typed();
    // The user asks for it.
    void request();
    // The text or the cursors changed in any other way: it follows, or closes.
    void update();
    void close();

    // --- What there is to see ---
    bool isOpen() const
    {
        return !rows.empty();
    }
    size_t rowCount() const
    {
        return rows.size();
    }
    const Suggestion& row(size_t index) const
    {
        return suggestions[rows[index]];
    }
    // Another one whenever the rows or the selected one may have changed.
    uint64_t changeCount() const
    {
        return changes;
    }
    size_t selected() const
    {
        return selection;
    }
    void select(size_t row);
    // One row goes on at the other end; a page stops there.
    void moveSelection(long rows);
    size_t wordStart() const // what's being completed begins there
    {
        return start;
    }

    // Puts the selected one into the text, at every cursor that has the same
    // letters before it. With `replaceRest`, the rest of the word goes.
    void accept(bool replaceRest);

private:
    // What's typed so far, if there can be suggestions for it: where it begins.
    struct Context
    {
        size_t start;
        bool isInclude; // the name of a file to include
        bool opens;     // by itself
    };
    std::optional<Context> context() const;
    std::string wordFrom(size_t offset) const; // up to the cursor
    void ask();
    void answered(std::vector<Suggestion> found, uint64_t version, size_t offset);
    void filter();
    void tellChanged();

    Host host;
    TextState* state = nullptr;
    Highlighter* highlighter = nullptr;

    bool active = false;   // whether it's open, or waits for an answer to open
    bool wasAsked = false; // by the user, not by typing
    bool wasMoved = false; // another one than the first was selected
    size_t start = 0;
    uint64_t question = 0; // that's to be answered; 0 for none
    uint64_t version = 0;  // of the text, and
    size_t head = 0;       // the cursor, that it has seen
    std::shared_ptr<bool> alive = std::make_shared<bool>(true); // answers may come after it's gone
    std::vector<Suggestion> suggestions;
    std::vector<size_t> rows; // those that fit
    size_t selection = 0;
    uint64_t changes = 0;
};

} // namespace osmium::editor
