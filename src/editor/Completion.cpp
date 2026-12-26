#include "editor/Completion.h"

#include "core/Characters.h"
#include "core/Fuzzy.h"
#include "core/Regex.h"

#include <algorithm>
#include <optional>
#include <utility>

namespace osmium::editor {

namespace {

bool isWordByte(char c) // of a character beyond ASCII, any
{
    unsigned char byte = static_cast<unsigned char>(c);
    return byte >= 0x80 || isWordCharacter(byte);
}

bool isDigit(char c)
{
    return c >= '0' && c <= '9';
}

// Where the file's name begins that's being typed, after the last slash, if
// the line up to here is an #include whose name isn't finished.
std::optional<size_t> includedName(std::string_view line)
{
    constexpr std::string_view blanks = " \t";
    auto skipBlanks = [&] { line.remove_prefix(std::min(line.find_first_not_of(blanks), line.size())); };
    size_t length = line.size();
    skipBlanks();
    if (!line.starts_with('#'))
    {
        return std::nullopt;
    }
    line.remove_prefix(1);
    skipBlanks();
    size_t word = 0;
    while (word < line.size() && isWordByte(line[word]))
    {
        ++word;
    }
    std::string_view directive = line.substr(0, word);
    if (directive != "include" && directive != "include_next" && directive != "import")
    {
        return std::nullopt;
    }
    line.remove_prefix(word);
    skipBlanks();
    if (line.empty() || (line[0] != '<' && line[0] != '"') || line.find(line[0] == '<' ? '>' : '"', 1) != line.npos)
    {
        return std::nullopt;
    }
    size_t slash = line.rfind('/');
    return length - line.size() + (slash == line.npos ? 1 : slash + 1);
}

} // namespace

Completion::Completion(Host completionHost) : host(std::move(completionHost))
{
}

void Completion::setText(TextState* newState, Highlighter* newHighlighter)
{
    if (newState != state)
    {
        close();
    }
    state = newState;
    highlighter = newHighlighter;
}

// --- When it opens and closes -----------------------------------------------------

std::optional<Completion::Context> Completion::context() const
{
    const Cursor& cursor = state->primaryCursor();
    if (cursor.hasSelection())
    {
        return std::nullopt;
    }
    const buffer::Rope& text = state->buffer().text();
    size_t line = text.lineOf(cursor.head);
    size_t lineStart = text.lineStart(line);
    if (cursor.head - lineStart > Lexer::longestLine)
    {
        return std::nullopt;
    }
    std::string before = text.text(lineStart, cursor.head);
    if (std::optional<size_t> name = includedName(before))
    {
        return Context{lineStart + *name, true, true};
    }
    size_t word = before.size();
    while (word > 0 && isWordByte(before[word - 1]))
    {
        --word;
    }
    Context result = {lineStart + word, false, false};

    // Whether what was typed last asks for it.
    std::vector<Lexer::Token> tokens;
    highlighter->read(line, before, tokens);
    TextKind kind = tokens.empty() ? TextKind::Plain : tokens.back().kind;
    if (before.empty() || !isCode(kind) || kind == TextKind::Number)
    {
        return result;
    }
    if (word < before.size())
    {
        result.opens = !isDigit(before[word]);
        return result;
    }
    char last = before.back();
    char other = before.size() > 1 ? before[before.size() - 2] : '\0';
    bool isStarter = host.starters(state->buffer()).contains(last);
    result.opens = isStarter && ((last == '.' && other != '.') || (last == '>' && other == '-') ||
                                 (last == ':' && other == ':'));
    return result;
}

std::string Completion::wordFrom(size_t offset) const
{
    return state->buffer().text().text(offset, state->primaryCursor().head);
}

void Completion::typed()
{
    if (!state)
    {
        return;
    }
    std::optional<Context> now = context();
    // One that was asked for goes on with the word, wherever that is.
    bool goesOn = active && now && now->start == start && now->start < state->primaryCursor().head;
    if (!now || !(now->opens || goesOn))
    {
        close();
        return;
    }
    if (!active || now->start != start)
    {
        close();
        active = true;
        start = now->start;
    }
    filter();
    ask();
}

void Completion::request()
{
    std::optional<Context> now = state ? context() : std::nullopt;
    if (!now)
    {
        return;
    }
    close();
    active = true;
    wasAsked = true;
    start = now->start;
    ask();
    if (question == 0)
    {
        close();
        host.tell("No suggestions");
    }
}

void Completion::update()
{
    if (!active || (state->buffer().version() == version && state->primaryCursor().head == head &&
                    !state->primaryCursor().hasSelection()))
    {
        return;
    }
    std::optional<Context> now = context();
    // Once the word's last letter is gone, it's over, unless it had opened without one.
    bool isLeft = !now || now->start != start || (state->primaryCursor().head == start && !now->opens && !wasAsked);
    if (isLeft)
    {
        close();
        return;
    }
    filter();
    ask();
}

void Completion::close()
{
    if (question != 0)
    {
        host.cancel(std::exchange(question, 0));
    }
    active = false;
    wasAsked = false;
    wasMoved = false;
    suggestions.clear();
    selection = 0;
    if (!rows.empty())
    {
        rows.clear();
        tellChanged();
    }
}

// --- What's in it -----------------------------------------------------------------

void Completion::ask()
{
    if (question != 0)
    {
        host.cancel(question);
    }
    version = state->buffer().version();
    head = state->primaryCursor().head;
    question = host.ask(state->buffer(), head,
                        [this, isThere = std::weak_ptr(alive), v = version, h = head](std::vector<Suggestion> found) {
                            if (!isThere.expired())
                            {
                                question = 0;
                                answered(std::move(found), v, h);
                            }
                        });
}

void Completion::answered(std::vector<Suggestion> found, uint64_t itsVersion, size_t offset)
{
    if (!active || itsVersion != state->buffer().version() || offset != state->primaryCursor().head)
    {
        return; // it's too late
    }
    std::string before = wasMoved && isOpen() ? row(selection).name + row(selection).parameters : "";
    suggestions = std::move(found);
    if (suggestions.empty() && wasAsked)
    {
        close();
        host.tell("No suggestions");
        return;
    }
    filter();
    for (size_t i = 0; !before.empty() && i < rows.size(); ++i)
    {
        if (row(i).name + row(i).parameters == before)
        {
            selection = i;
            break;
        }
    }
    tellChanged();
}

void Completion::tellChanged()
{
    ++changes;
    host.changed();
}

// Lists those that fit what's typed now, in the server's order.
void Completion::filter()
{
    std::string word = wordFrom(start);
    std::optional<size_t> selectedBefore = wasMoved && isOpen() ? std::optional(rows[selection]) : std::nullopt;
    bool wasOpen = isOpen();
    rows.clear();
    for (size_t i = 0; i < suggestions.size(); ++i)
    {
        if (word.empty() || fuzzyMatch(word, suggestions[i].filter))
        {
            rows.push_back(i);
        }
    }
    // Nothing is left to be done for a word that's there already.
    if (!wasAsked && !rows.empty() && !word.empty())
    {
        const Suggestion& first = row(0);
        if (first.others.empty() && std::string_view(first.text).substr(0, first.brackets) == word)
        {
            rows.clear();
        }
    }
    auto kept = selectedBefore ? std::ranges::find(rows, *selectedBefore) : rows.end();
    selection = kept != rows.end() ? static_cast<size_t>(kept - rows.begin()) : 0;
    wasMoved = kept != rows.end();
    if (wasOpen || isOpen())
    {
        tellChanged();
    }
}

void Completion::select(size_t row)
{
    if (row < rows.size())
    {
        selection = row;
        wasMoved = true;
        tellChanged();
    }
}

void Completion::moveSelection(long by)
{
    if (rows.empty())
    {
        return;
    }
    long count = static_cast<long>(rows.size());
    long to = static_cast<long>(selection) + by;
    bool isOne = by == 1 || by == -1;
    select(static_cast<size_t>(isOne ? (to + count) % count : std::clamp(to, 0L, count - 1)));
}

// --- Accepting --------------------------------------------------------------------

void Completion::accept(bool replaceRest)
{
    if (!isOpen())
    {
        return;
    }
    Suggestion chosen = row(selection);
    std::string word = wordFrom(start);
    bool isPath = context() && context()->isInclude;
    close();

    // A line break in it goes on where the cursor's line begins.
    const Buffer& buffer = state->buffer();
    if (chosen.text.contains('\n'))
    {
        size_t line = buffer.text().lineOf(state->primaryCursor().head);
        std::string indent = buffer.text().text(buffer.text().lineStart(line),
                                                std::min(buffer.lineIndentEnd(line), state->primaryCursor().head));
        for (size_t at = chosen.text.find('\n'); at != std::string::npos; at = chosen.text.find('\n', at + 1))
        {
            chosen.text.insert(at + 1, indent);
            chosen.cursor += at < chosen.cursor ? indent.size() : 0;
        }
    }

    auto lettersBefore = [&](const Cursor& cursor) {
        return !cursor.hasSelection() && cursor.head >= word.size() &&
               buffer.text().text(cursor.head - word.size(), cursor.head) == word;
    };
    state->editWithOthers(chosen.others, [&](const Cursor& cursor) -> TextState::CursorEdit {
        if (!lettersBefore(cursor))
        {
            size_t from = cursor.start();
            return {from, from, "", Cursor{cursor.head - from, cursor.anchor - from, cursor.goalColumn}};
        }
        size_t lineEnd = buffer.lineContentEnd(buffer.text().lineOf(cursor.head));
        std::string after = buffer.text().text(cursor.head, std::min(lineEnd, cursor.head + 1000));
        size_t rest = 0;
        while (rest < after.size() && (isWordByte(after[rest]) || (isPath && !std::string_view("/>\"").contains(after[rest]))))
        {
            ++rest;
        }
        // What closes an #include may be there already.
        bool isClosed = isPath && !chosen.text.empty() && std::string_view(">\"").contains(chosen.text.back());
        if (isClosed && after.size() > rest && after[rest] == chosen.text.back() && (replaceRest || rest == 0))
        {
            return {cursor.head - word.size(), cursor.head + rest + 1, chosen.text, std::nullopt};
        }
        rest = replaceRest ? rest : 0;
        // So may the brackets.
        bool hasBrackets = chosen.brackets < chosen.text.size() && rest < after.size() &&
                           after[rest] == chosen.text[chosen.brackets];
        std::string text = hasBrackets ? chosen.text.substr(0, chosen.brackets) : chosen.text;
        size_t cursorIn = std::min(chosen.cursor, text.size());
        return {cursor.head - word.size(), cursor.head + rest, std::move(text), Cursor{cursorIn, cursorIn, std::nullopt}};
    });

    // Typing the closing bracket steps over the one that's there now.
    char closer = chosen.cursor < chosen.text.size() ? chosen.text[chosen.cursor] : '\0';
    if (closer == ')' || closer == '>')
    {
        std::vector<size_t> closers;
        for (const Cursor& cursor : state->cursors())
        {
            if (cursor.head < buffer.text().size() && buffer.text().text(cursor.head, cursor.head + 1)[0] == closer &&
                !cursor.hasSelection())
            {
                closers.push_back(cursor.head);
            }
        }
        std::ranges::for_each(closers, [&](size_t offset) { state->addCloser(offset); });
    }
}

} // namespace osmium::editor
