#include "editor/Brackets.h"

#include <algorithm>
#include <iterator>
#include <string>
#include <utility>

namespace osmium::editor {

namespace {

// Goes through a line's brackets, given its tokens.
void addBrackets(std::string_view text, size_t start, std::span<const Lexer::Token> tokens, std::string_view wanted,
                 std::vector<Bracket>& found)
{
    for (size_t at = text.find_first_of(wanted); at != std::string_view::npos; at = text.find_first_of(wanted, at + 1))
    {
        while (!tokens.empty() && tokens.front().end <= at)
        {
            tokens = tokens.subspan(1);
        }
        if (tokens.empty() || isCode(tokens.front().kind)) // none: a very long line's end
        {
            found.push_back({start + at, text[at]});
        }
    }
}

std::string charactersOf(std::span<const LanguagePair> pairs)
{
    std::string all;
    for (const LanguagePair& pair : pairs)
    {
        if (!pair.isQuote())
        {
            all += {pair.open, pair.close};
        }
    }
    return all;
}

// The partner of the bracket at `offset`, by reading the text from its start.
std::optional<size_t> partnerIn(const buffer::Rope& text, Lexer& lexer, size_t offset, const LanguagePair& pair,
                                const std::atomic<bool>& cancelled)
{
    constexpr size_t linesAtOnce = 1000;
    const std::string wanted = {pair.open, pair.close};
    std::vector<size_t> open;
    std::vector<Lexer::Token> tokens;
    std::vector<Bracket> brackets;
    Lexer::State state = Lexer::start;
    for (size_t line = 0; line < text.lineCount() && !cancelled; line += linesAtOnce)
    {
        size_t start = text.lineStart(line);
        std::string some = text.text(start, text.lineStart(line + linesAtOnce));
        for (size_t at = 0; at < some.size();)
        {
            std::string_view one = std::string_view(some).substr(at, some.find('\n', at) - at);
            tokens.clear();
            state = lexer.read(one, state, &tokens);
            brackets.clear();
            addBrackets(one, start + at, tokens, wanted, brackets);
            at += one.size() + 1;
            for (const Bracket& bracket : brackets)
            {
                if (bracket.character == pair.open)
                {
                    open.push_back(bracket.offset);
                    continue;
                }
                std::optional<size_t> opening = open.empty() ? std::nullopt : std::optional(open.back());
                if (bracket.offset == offset)
                {
                    return opening;
                }
                if (opening == offset)
                {
                    return bracket.offset;
                }
                if (opening)
                {
                    open.pop_back();
                }
            }
        }
    }
    return std::nullopt;
}

} // namespace

std::optional<std::vector<Bracket>> bracketsIn(const Buffer& buffer, Highlighter& highlighter, size_t line,
                                               std::string_view wanted)
{
    const buffer::Rope& rope = buffer.text();
    size_t start = rope.lineStart(line);
    size_t end = rope.lineEnd(line);
    if (end - start > bracketSearchBytes)
    {
        return std::nullopt;
    }
    std::vector<Bracket> found;
    std::string text = rope.text(start, end);
    if (text.find_first_of(wanted) == std::string::npos)
    {
        return found;
    }
    std::vector<Lexer::Token> tokens;
    highlighter.read(line, text, tokens);
    if (tokens.empty())
    {
        return std::nullopt;
    }
    addBrackets(text, start, tokens, wanted, found);
    return found;
}

BracketSearch openBracketBefore(const Buffer& buffer, Highlighter& highlighter, size_t offset,
                                std::span<const LanguagePair> pairs, size_t bytes)
{
    const buffer::Rope& rope = buffer.text();
    const std::string wanted = charactersOf(pairs);
    std::vector<size_t> closed(pairs.size(), 0); // of each kind, how many that still need their opening one
    for (size_t line = rope.lineOf(offset) + 1; line-- > 0;)
    {
        size_t start = rope.lineStart(line);
        std::optional<std::vector<Bracket>> brackets =
            offset - start <= bytes ? bracketsIn(buffer, highlighter, line, wanted) : std::nullopt;
        if (!brackets)
        {
            return {.found = {}, .isComplete = false};
        }
        for (auto bracket = brackets->rbegin(); bracket != brackets->rend(); ++bracket)
        {
            if (bracket->offset >= offset)
            {
                continue;
            }
            auto pair = std::ranges::find_if(pairs, [&](const LanguagePair& p) {
                return p.open == bracket->character || p.close == bracket->character;
            });
            size_t& waiting = closed[static_cast<size_t>(pair - pairs.begin())];
            if (bracket->character == pair->close)
            {
                ++waiting;
            }
            else if (waiting == 0)
            {
                return {.found = bracket->offset};
            }
            else
            {
                --waiting;
            }
        }
    }
    return {};
}

BracketSearch closingBracketOf(const Buffer& buffer, Highlighter& highlighter, size_t offset, const LanguagePair& pair,
                               size_t bytes)
{
    const buffer::Rope& rope = buffer.text();
    const std::string wanted = {pair.open, pair.close};
    size_t open = 0;
    for (size_t line = rope.lineOf(offset); line < rope.lineCount(); ++line)
    {
        bool isNear = rope.lineStart(line) <= offset + bytes;
        std::optional<std::vector<Bracket>> brackets =
            isNear ? bracketsIn(buffer, highlighter, line, wanted) : std::nullopt;
        if (!brackets)
        {
            return {.found = {}, .isComplete = false};
        }
        for (const Bracket& bracket : *brackets)
        {
            if (bracket.offset <= offset)
            {
                continue;
            }
            if (bracket.character == pair.open)
            {
                ++open;
            }
            else if (open-- == 0)
            {
                return {.found = bracket.offset};
            }
        }
    }
    return {};
}

BracketMatcher::BracketMatcher(Host matcherHost) : host(std::move(matcherHost))
{
}

BracketMatcher::~BracketMatcher()
{
    cancel();
}

void BracketMatcher::cancel()
{
    if (cancelSearch)
    {
        *std::exchange(cancelSearch, nullptr) = true;
    }
}

void BracketMatcher::update(TextState* newState, Highlighter* highlighter)
{
    const Language* newLanguage = highlighter ? highlighter->language() : nullptr;
    if (!newState || !newLanguage)
    {
        cancel();
        state = nullptr;
        current.reset();
        going = false;
        return;
    }
    const Buffer& buffer = newState->buffer();
    size_t newHead = newState->primaryCursor().head;
    // More colors make no difference to a worker, which reads all by itself.
    if (state == newState && language == newLanguage && head == newHead && textVersion == buffer.version() &&
        (isFar || colorVersion == highlighter->version()))
    {
        return;
    }
    state = newState;
    language = newLanguage;
    head = newHead;
    textVersion = buffer.version();
    colorVersion = highlighter->version();
    current.reset();
    going = false;
    isFar = false;
    cancel();

    // The one after the cursor, or else the one before it.
    const buffer::Rope& rope = buffer.text();
    std::string around = rope.text(head > 0 ? head - 1 : 0, std::min(rope.size(), head + 1));
    for (size_t offset : {head, head - 1})
    {
        if (offset >= rope.size()) // also before the start
        {
            continue;
        }
        char character = offset == head ? around.back() : around.front();
        auto pair = std::ranges::find_if(language->pairs, [&](const LanguagePair& p) {
            return !p.isQuote() && (p.open == character || p.close == character);
        });
        if (pair == language->pairs.end())
        {
            continue;
        }
        const std::string wanted = {character};
        std::optional<std::vector<Bracket>> inLine = bracketsIn(buffer, *highlighter, rope.lineOf(offset), wanted);
        if (inLine && !std::ranges::contains(*inLine, offset, &Bracket::offset))
        {
            continue; // in a string, say
        }
        bool isOpening = pair->open == character;
        BracketSearch near = isOpening ? closingBracketOf(buffer, *highlighter, offset, *pair)
                                       : openBracketBefore(buffer, *highlighter, offset, {&*pair, 1});
        current = Match{offset, near.found, near.found || near.isComplete};
        isFar = !current->isKnown;
        if (isFar)
        {
            // It reads the text from the start, so it needn't know what the
            // highlighter knows so far.
            cancelSearch = std::make_shared<std::atomic<bool>>(false);
            host.runInBackground([weak = weak_from_this(), cancelled = cancelSearch, text = rope, offset, found = *pair,
                                  lexer = highlighter->anotherLexer()]() -> std::function<void()> {
                std::optional<size_t> partner = partnerIn(text, *lexer, offset, found, *cancelled);
                return [weak, cancelled, partner] {
                    std::shared_ptr<BracketMatcher> self = weak.lock();
                    if (!self || *cancelled)
                    {
                        return;
                    }
                    self->cancelSearch.reset();
                    self->current->partner = partner;
                    self->current->isKnown = true;
                    self->host.changed();
                    if (std::exchange(self->going, false))
                    {
                        self->go();
                        self->host.moved();
                    }
                };
            });
        }
        return;
    }
}

void BracketMatcher::goToPartner()
{
    if (current && !current->isKnown)
    {
        going = true;
    }
    else
    {
        go();
    }
}

void BracketMatcher::go()
{
    if (state && current && current->partner)
    {
        // On the same side of it, so that doing it again goes back.
        state->setCursor(*current->partner + (current->offset == head ? 0 : 1), false);
    }
}

} // namespace osmium::editor
