#pragma once

// Brackets that belong together (spec §8.5), as the file's language has them
// (Language::pairs). Those in strings and comments don't count.

#include "editor/Buffer.h"
#include "editor/Highlighter.h"
#include "editor/Language.h"
#include "editor/TextState.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace osmium::editor {

struct Bracket
{
    size_t offset;
    char character;
};

// Those of `wanted` in a line, in order. Nothing if it isn't known what's a
// string and what isn't, or if the line is very long.
std::optional<std::vector<Bracket>> bracketsIn(const Buffer& buffer, Highlighter& highlighter, size_t line,
                                               std::string_view wanted);

// Of a search that only goes through so much text.
struct BracketSearch
{
    std::optional<size_t> found;
    bool isComplete = true; // else it may be further away
};
constexpr size_t bracketSearchBytes = 32 * 1024; // takes a millisecond or so
// The nearest bracket before `offset` that isn't closed before it.
BracketSearch openBracketBefore(const Buffer& buffer, Highlighter& highlighter, size_t offset,
                                std::span<const LanguagePair> pairs, size_t bytes = bracketSearchBytes);
// The one that closes the bracket at `offset`.
BracketSearch closingBracketOf(const Buffer& buffer, Highlighter& highlighter, size_t offset, const LanguagePair& pair,
                               size_t bytes = bracketSearchBytes);

// The bracket next to a pane's cursor, and its partner. If that's far away, a
// worker looks for it.
class BracketMatcher : public std::enable_shared_from_this<BracketMatcher>
{
public:
    using Job = std::function<std::function<void()>()>; // as Finder's
    struct Host
    {
        std::function<void(Job)> runInBackground;
        std::function<void()> changed; // there's something new to see
        std::function<void()> moved;   // it moved the cursor
    };
    explicit BracketMatcher(Host host); // it must be in a shared_ptr
    ~BracketMatcher();

    // After anything that may make a difference. Null for no text.
    void update(TextState* state, Highlighter* highlighter);

    struct Match
    {
        size_t offset;
        std::optional<size_t> partner;
        bool isKnown = true; // whether it has one
    };
    const std::optional<Match>& match() const
    {
        return current;
    }
    // Moves the cursor to the partner, now or once it's found.
    void goToPartner();

private:
    void cancel();
    void go();

    Host host;
    TextState* state = nullptr;
    std::optional<Match> current;
    bool going = false; // when it's found
    bool isFar = false; // a worker looked for it, or does
    // What it was found for.
    const Language* language = nullptr;
    size_t head = 0;
    uint64_t textVersion = 0;
    uint64_t colorVersion = 0;
    std::shared_ptr<std::atomic<bool>> cancelSearch; // set, it gives up; null if there's none
};

} // namespace osmium::editor
