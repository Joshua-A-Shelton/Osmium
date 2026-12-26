#include "editor/Typing.h"

#include "core/Characters.h"
#include "editor/Brackets.h"

#include <algorithm>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace osmium::editor {

namespace {

// How much text an edit may read: to know its colors, and for the bracket that
// one belongs to. That's some milliseconds. More than this is pasted as it is.
constexpr size_t mostText = 256 * 1024;

constexpr std::string_view blanks = " \t";

// What the language says about places in a text, as it is now.
class Reader
{
public:
    Reader(const TextState& state, Highlighter& itsHighlighter)
        : buffer(state.buffer()), rope(buffer.text()), highlighter(itsHighlighter), language(highlighter.language())
    {
        highlighter.catchUp(mostText);
        for (const LanguagePair& pair : language ? language->pairs : std::vector<LanguagePair>())
        {
            if (!pair.isQuote())
            {
                brackets += {pair.open, pair.close};
            }
        }
    }

    // --- Lines ---
    std::string indentText(size_t line, size_t upTo = std::string_view::npos) const
    {
        return rope.text(rope.lineStart(line), std::min(buffer.lineIndentEnd(line), upTo));
    }
    size_t columns(std::string_view text) const
    {
        return columnsOf(text, buffer.tabWidth());
    }
    bool isBlank(size_t line) const
    {
        return buffer.lineIndentEnd(line) == buffer.lineContentEnd(line);
    }
    // Whether there are only blanks before it in its line.
    bool isFirst(size_t offset) const
    {
        return buffer.lineIndentEnd(rope.lineOf(offset)) >= offset;
    }
    // 0 at the end of the text.
    char at(size_t offset) const
    {
        return offset < rope.size() ? rope.text(offset, offset + 1)[0] : '\0';
    }
    // After the blanks from there on.
    size_t skipBlanks(size_t offset) const
    {
        size_t end = buffer.lineContentEnd(rope.lineOf(offset));
        while (offset < end && blanks.contains(at(offset)))
        {
            ++offset;
        }
        return offset;
    }

    // --- Text and code ---
    // What a blank typed there would be: in a string, it's a part of that.
    // Plain if it isn't known.
    TextKind kindAt(size_t offset)
    {
        size_t line = rope.lineOf(offset);
        size_t start = rope.lineStart(line);
        if (!language || offset - start >= Lexer::longestLine)
        {
            return TextKind::Plain;
        }
        std::vector<Lexer::Token> tokens;
        highlighter.read(line, rope.text(start, offset) + ' ', tokens);
        return tokens.empty() ? TextKind::Plain : tokens.back().kind;
    }
    bool isCodeAt(size_t offset)
    {
        return isCode(kindAt(offset));
    }

    // --- Brackets ---
    const LanguagePair* closedBy(char c) const
    {
        return find([&](const LanguagePair& pair) { return !pair.isQuote() && pair.close == c; });
    }
    const LanguagePair* openedBy(char c) const // quotes too
    {
        return find([&](const LanguagePair& pair) { return pair.open == c; });
    }
    std::optional<size_t> openerOf(size_t closer)
    {
        const LanguagePair* pair = closedBy(at(closer));
        return pair ? openBracketBefore(buffer, highlighter, closer, {pair, 1}, mostText).found : std::nullopt;
    }
    std::optional<size_t> openerAround(size_t offset)
    {
        return openBracketBefore(buffer, highlighter, offset, language->pairs, mostText).found;
    }

    // The brackets of an offset's line before it whose other one isn't there
    // too: the last closing one, and the last opening one after that.
    struct Unmatched
    {
        std::optional<size_t> closer;
        std::optional<size_t> opener;
    };
    Unmatched unmatchedBefore(size_t offset)
    {
        Unmatched result;
        std::vector<Bracket> open;
        std::vector<Bracket> all =
            bracketsIn(buffer, highlighter, rope.lineOf(offset), brackets).value_or(std::vector<Bracket>());
        for (const Bracket& bracket : all)
        {
            const LanguagePair* pair = closedBy(bracket.character);
            if (bracket.offset >= offset)
            {
                break;
            }
            if (!pair)
            {
                open.push_back(bracket);
                continue;
            }
            auto opener = std::ranges::find(open.rbegin(), open.rend(), pair->open, &Bracket::character);
            if (opener == open.rend())
            {
                result.closer = bracket.offset;
                open.clear();
            }
            else
            {
                open.erase(opener.base() - 1, open.end());
            }
        }
        result.opener = open.empty() ? std::nullopt : std::optional(open.back().offset);
        return result;
    }

    // --- Levels ---
    // The indentation of what's there: that of its line, but if it began with
    // a bracket that's closed in that line, of the one with that bracket.
    std::string levelOf(size_t offset)
    {
        constexpr int most = 20;
        for (int i = 0; i < most; ++i)
        {
            std::optional<size_t> closer = unmatchedBefore(offset).closer;
            std::optional<size_t> opener = closer ? openerOf(*closer) : std::nullopt;
            if (!opener)
            {
                break;
            }
            offset = *opener;
        }
        return indentText(rope.lineOf(offset), offset);
    }
    std::string deeper(std::string level) const
    {
        return level + buffer.indentation().level();
    }
    // Of a line after what's before this offset.
    std::string levelAfter(size_t offset)
    {
        std::string level = levelOf(offset);
        return unmatchedBefore(offset).opener ? deeper(std::move(level)) : level;
    }
    // Of a new line there, going by the one before. Labels and directives often
    // have a level of their own, so they don't count.
    std::string levelBefore(size_t line)
    {
        constexpr size_t most = 1000;
        for (size_t above = line; above-- > 0 && line - above < most;)
        {
            if (isBlank(above) || isDirective(above) || at(lastOf(above)) == ':')
            {
                continue;
            }
            return levelAfter(buffer.lineContentEnd(above));
        }
        return {};
    }
    bool isDirective(size_t line)
    {
        size_t start = buffer.lineIndentEnd(line);
        return start < buffer.lineContentEnd(line) && kindAfter(start) == TextKind::Directive;
    }

    const Buffer& buffer;
    const buffer::Rope& rope;
    Highlighter& highlighter;
    const Language* language;

private:
    template <typename Fits>
    const LanguagePair* find(Fits fits) const
    {
        if (!language)
        {
            return nullptr;
        }
        auto found = std::ranges::find_if(language->pairs, fits);
        return found != language->pairs.end() ? &*found : nullptr;
    }
    // Of the character there.
    TextKind kindAfter(size_t offset)
    {
        size_t line = rope.lineOf(offset);
        size_t start = rope.lineStart(line);
        std::vector<Lexer::Token> tokens;
        highlighter.read(line, rope.text(start, std::min(rope.lineEnd(line), start + Lexer::longestLine)), tokens);
        auto token = std::ranges::upper_bound(tokens, offset - start, {}, &Lexer::Token::end);
        return token != tokens.end() ? token->kind : TextKind::Plain;
    }
    // The last character of a line that isn't blank.
    size_t lastOf(size_t line) const
    {
        size_t start = rope.lineStart(line);
        std::string text = rope.text(start, buffer.lineContentEnd(line));
        size_t last = text.find_last_not_of(blanks);
        return start + (last == std::string::npos ? 0 : last);
    }

    std::string brackets; // all of them
};

// The lines that have cursors or selections, in order. One that a selection
// only touches the start of isn't meant.
std::vector<size_t> linesOf(const TextState& state)
{
    const buffer::Rope& rope = state.buffer().text();
    std::vector<size_t> lines;
    for (const Cursor& cursor : state.cursors())
    {
        size_t first = rope.lineOf(cursor.start());
        size_t last = rope.lineOf(cursor.end());
        if (last > first && rope.lineStart(last) == cursor.end())
        {
            --last;
        }
        for (size_t line = lines.empty() ? first : std::max(first, lines.back() + 1); line <= last; ++line)
        {
            lines.push_back(line);
        }
    }
    return lines;
}

// Replacements that aren't at the cursors.
class LineEdits
{
public:
    void add(size_t start, size_t end, std::string text)
    {
        ranges.push_back({start, end});
        texts.push_back(std::move(text));
    }
    void apply(TextState& state)
    {
        if (!ranges.empty())
        {
            state.replaceAll(ranges, [&](size_t index) { return texts[index]; });
        }
    }

private:
    std::vector<TextRange> ranges;
    std::vector<std::string> texts;
};

// Indents a line up to this column.
void addIndent(LineEdits& edits, const Buffer& buffer, size_t line, size_t column)
{
    size_t start = buffer.text().lineStart(line);
    size_t end = buffer.lineIndentEnd(line);
    std::string indent = buffer.indentation().upTo(column);
    if (indent != buffer.text().text(start, end))
    {
        edits.add(start, end, std::move(indent));
    }
}

void indentBy(TextState& state, bool isDeeper)
{
    const Buffer& buffer = state.buffer();
    size_t width = buffer.indentation().width;
    LineEdits edits;
    for (size_t line : linesOf(state))
    {
        size_t end = buffer.lineIndentEnd(line);
        size_t column = buffer.columnOf(end);
        if (isDeeper && end < buffer.lineContentEnd(line))
        {
            addIndent(edits, buffer, line, column + width);
        }
        else if (!isDeeper && column > 0)
        {
            addIndent(edits, buffer, line, column - std::min(column, width));
        }
    }
    edits.apply(state);
}

// --- Pasting ------------------------------------------------------------------

// Moves the lines of a pasted text to the level they're at. They keep what's
// between them: they're all moved by as much.
void addPastedLines(LineEdits& edits, Reader& reader, const TextRange& pasted)
{
    const Buffer& buffer = reader.buffer;
    const buffer::Rope& rope = reader.rope;
    size_t firstLine = rope.lineOf(pasted.start);
    size_t lastLine = rope.lineOf(pasted.end);
    size_t firstText = reader.skipBlanks(pasted.start);
    size_t firstOwn = reader.columns(rope.text(pasted.start, firstText)); // how far the text itself has it
    bool isAlone = reader.isFirst(pasted.start);
    bool hasText = firstText < std::min(pasted.end, buffer.lineContentEnd(firstLine));
    if ((firstLine == lastLine && !(isAlone && hasText && firstOwn > 0)) || !reader.isCodeAt(pasted.start))
    {
        return;
    }

    // Where the first line belongs: where the cursor was, or from the start of
    // a line, what the lines before it say.
    std::string landing;
    std::optional<size_t> opener = isAlone && hasText ? reader.openerOf(firstText) : std::nullopt;
    if (opener)
    {
        landing = reader.levelOf(*opener);
    }
    else if (!isAlone)
    {
        landing = reader.levelOf(pasted.start);
    }
    else if (pasted.start > rope.lineStart(firstLine))
    {
        landing = reader.indentText(firstLine, pasted.start);
    }
    else
    {
        landing = reader.levelBefore(firstLine);
    }
    if (isAlone && hasText)
    {
        addIndent(edits, buffer, firstLine, reader.columns(landing));
    }

    // The others, without what a string goes on in, or directives.
    std::vector<size_t> lines;
    std::optional<size_t> least; // the one that's indented least; of several, one that closes something
    auto isBefore = [&](size_t line, size_t other) {
        size_t text = buffer.lineIndentEnd(line);
        size_t otherText = buffer.lineIndentEnd(other);
        size_t column = buffer.columnOf(text);
        size_t otherColumn = buffer.columnOf(otherText);
        return column < otherColumn ||
               (column == otherColumn && reader.closedBy(reader.at(text)) && !reader.closedBy(reader.at(otherText)));
    };
    for (size_t line = firstLine + 1; line <= lastLine; ++line)
    {
        TextKind before = reader.kindAt(rope.lineStart(line));
        if (reader.isBlank(line) || buffer.lineIndentEnd(line) >= pasted.end || before == TextKind::String ||
            before == TextKind::Escape || reader.isDirective(line))
        {
            continue;
        }
        lines.push_back(line);
        if (!least || isBefore(line, *least))
        {
            least = line;
        }
    }
    if (least)
    {
        size_t from = firstOwn;
        size_t to = reader.columns(landing);
        if (!isAlone || !hasText || firstOwn == 0)
        {
            // The first line was probably copied without its indentation, so
            // it doesn't tell. The brackets do: whether they're in one that
            // the first line opens.
            size_t text = buffer.lineIndentEnd(*least);
            from = buffer.columnOf(text);
            std::optional<size_t> theirs = reader.openerOf(text);
            std::optional<size_t> around = theirs ? theirs : reader.openerAround(text);
            if (theirs && *theirs < rope.lineStart(firstLine))
            {
                to = reader.columns(reader.levelOf(*theirs));
            }
            else if (!theirs && around && *around >= rope.lineStart(firstLine))
            {
                to = reader.columns(reader.deeper(landing));
            }
        }
        for (size_t line : lines)
        {
            size_t column = buffer.columnOf(buffer.lineIndentEnd(line));
            addIndent(edits, buffer, line, column + to - std::min(column + to, from));
        }
    }

    // What was after the cursor stays as far in as it was.
    if (isAlone && lastLine > firstLine && buffer.lineIndentEnd(lastLine) >= pasted.end && !reader.isBlank(lastLine))
    {
        size_t end = buffer.lineIndentEnd(lastLine);
        std::string indent = reader.indentText(firstLine, pasted.start) + rope.text(pasted.end, end);
        if (reader.columns(indent) != buffer.columnOf(end))
        {
            // With the line break before it, so that the cursor goes along.
            indent = "\n" + buffer.indentation().upTo(reader.columns(indent));
            edits.add(rope.lineStart(lastLine) - 1, end, std::move(indent));
        }
    }
}

// --- Comments -------------------------------------------------------------------

// The part of a line that isn't blank.
TextRange contentOf(const Buffer& buffer, size_t line)
{
    size_t start = buffer.lineIndentEnd(line);
    std::string text = buffer.text().text(start, buffer.lineContentEnd(line));
    return {start, start + text.find_last_not_of(blanks) + 1};
}

void toggleLineComments(LineEdits& edits, const Buffer& buffer, std::span<const size_t> lines, const std::string& mark)
{
    const buffer::Rope& rope = buffer.text();
    auto startsWithMark = [&](size_t line) {
        size_t start = buffer.lineIndentEnd(line);
        return rope.text(start, std::min(rope.size(), start + mark.size())) == mark;
    };
    if (std::ranges::all_of(lines, startsWithMark))
    {
        for (size_t line : lines)
        {
            size_t start = buffer.lineIndentEnd(line);
            size_t end = start + mark.size();
            end += end < rope.size() && rope.text(end, end + 1) == " " ? 1 : 0;
            edits.add(start, end, "");
        }
        return;
    }
    // All in one column, that of the line that's indented least.
    size_t column = std::string::npos;
    for (size_t line : lines)
    {
        column = std::min(column, buffer.columnOf(buffer.lineIndentEnd(line)));
    }
    for (size_t line : lines)
    {
        // With the blanks before it, so that a cursor there goes along.
        size_t start = rope.lineStart(line);
        size_t end = std::min(buffer.offsetAtColumn(line, static_cast<double>(column)), buffer.lineIndentEnd(line));
        edits.add(start, end, rope.text(start, end) + mark + " ");
    }
}

// The lines of each cursor become one comment.
void toggleBlockComments(LineEdits& edits, const TextState& state, std::span<const size_t> lines,
                         const Language& language)
{
    const Buffer& buffer = state.buffer();
    const buffer::Rope& rope = buffer.text();
    const std::string& open = language.blockCommentStart;
    const std::string& close = language.blockCommentEnd;
    std::vector<TextRange> parts;
    for (size_t i = 0; i < lines.size(); ++i)
    {
        TextRange content = contentOf(buffer, lines[i]);
        bool goesOn = std::ranges::any_of(state.cursors(), [&](const Cursor& cursor) {
            return !parts.empty() && cursor.start() <= parts.back().end && cursor.end() >= content.start;
        });
        goesOn ? void(parts.back().end = content.end) : parts.push_back(content);
    }
    auto isComment = [&](const TextRange& part) {
        std::string text = rope.text(part.start, part.end);
        return text.size() >= open.size() + close.size() && text.starts_with(open) && text.ends_with(close);
    };
    bool all = std::ranges::all_of(parts, isComment);
    for (const TextRange& part : parts)
    {
        if (all)
        {
            size_t start = part.start + open.size();
            size_t end = part.end - close.size();
            start += start < end && rope.text(start, start + 1) == " " ? 1 : 0;
            end -= start < end && rope.text(end - 1, end) == " " ? 1 : 0;
            edits.add(part.start, start, "");
            edits.add(end, part.end, "");
        }
        else if (!isComment(part))
        {
            edits.add(part.start, part.start, open + " ");
            edits.add(part.end, part.end, " " + close);
        }
    }
}

} // namespace

void typeText(TextState& state, Highlighter& highlighter, std::string_view text, bool closePairs)
{
    Reader reader(state, highlighter);
    const LanguagePair* opened = text.size() == 1 && closePairs ? reader.openedBy(text[0]) : nullptr;
    const LanguagePair* closed = text.size() == 1 ? reader.closedBy(text[0]) : nullptr;
    auto isOver = [&](const Cursor& cursor) {
        return closePairs && text.size() == 1 && !cursor.hasSelection() && reader.at(cursor.head) == text[0] &&
               state.isAddedCloser(cursor.head) && reader.kindAt(cursor.head) != TextKind::Escape; // as in \"
    };
    if (std::ranges::all_of(state.cursors(), isOver))
    {
        state.stepOverClosers();
        return;
    }
    if (!opened && !closed)
    {
        state.type(text);
        return;
    }
    if (opened && std::ranges::any_of(state.cursors(), &Cursor::hasSelection))
    {
        state.editEach(Buffer::EditKind::Other, [&](const Cursor& c) -> TextState::CursorEdit {
            size_t size = c.end() - c.start();
            std::string around = opened->open + reader.rope.text(c.start(), c.end()) + opened->close;
            bool isBackwards = c.head < c.anchor;
            return {c.start(), c.end(), std::move(around),
                    Cursor{isBackwards ? 1 : 1 + size, isBackwards ? 1 + size : 1, std::nullopt}};
        });
        return;
    }

    // Whether a closing one goes there too.
    auto closes = [&](size_t offset) {
        char next = reader.at(offset);
        bool isFree = next == '\0' || std::string_view(" \t\r\n").contains(next) || reader.closedBy(next);
        if (!opened || !isFree || !reader.isCodeAt(offset))
        {
            return false;
        }
        // A quote after a letter is an apostrophe, or a digit's separator, and
        // after another quote, there's more than one to come.
        std::string before = reader.rope.text(reader.buffer.previousBoundary(offset), offset);
        return !opened->isQuote() || before.empty() ||
               (before[0] != opened->open && !isWordCharacter(static_cast<unsigned char>(before[0])));
    };
    std::vector<bool> added;
    state.editEach(Buffer::EditKind::Typing, [&](const Cursor& c) -> TextState::CursorEdit {
        added.push_back(false);
        if (isOver(c))
        {
            return {c.head, c.head + 1, std::string(text)}; // as others don't
        }
        if (!c.hasSelection() && closes(c.head))
        {
            added.back() = true;
            return {c.head, c.head, {opened->open, opened->close}, Cursor{1, 1, std::nullopt}};
        }
        if (closed && !c.hasSelection() && reader.isFirst(c.head) && reader.isCodeAt(c.head))
        {
            std::optional<size_t> opener =
                openBracketBefore(reader.buffer, highlighter, c.head, {closed, 1}, mostText).found;
            if (opener)
            {
                size_t start = reader.rope.lineStart(reader.rope.lineOf(c.head));
                return {start, c.head, reader.levelOf(*opener) + closed->close};
            }
        }
        return {c.start(), c.end(), std::string(text)};
    });
    for (size_t i = 0; i < added.size() && added.size() == state.cursors().size(); ++i)
    {
        if (added[i])
        {
            state.addCloser(state.cursors()[i].head);
        }
    }
}

void deleteLeft(TextState& state, Highlighter& highlighter, bool closePairs)
{
    Reader reader(state, highlighter);
    auto isEmptyPair = [&](const Cursor& c) {
        if (c.hasSelection() || c.head == 0)
        {
            return false;
        }
        const LanguagePair* pair = reader.openedBy(reader.at(c.head - 1));
        // Two quotes may also be the ends of two strings.
        return pair && reader.at(c.head) == pair->close && (!pair->isQuote() || state.isAddedCloser(c.head));
    };
    if (!closePairs || std::ranges::none_of(state.cursors(), isEmptyPair))
    {
        state.deleteBackward();
        return;
    }
    state.editEach(Buffer::EditKind::Deleting, [&](const Cursor& c) -> TextState::CursorEdit {
        if (c.hasSelection())
        {
            return {c.start(), c.end(), {}};
        }
        return {reader.buffer.previousBoundary(c.head), c.head + (isEmptyPair(c) ? 1 : 0), {}};
    });
}

void breakLine(TextState& state, Highlighter& highlighter)
{
    Reader reader(state, highlighter);
    if (!reader.language)
    {
        state.newline();
        return;
    }
    const std::string lineBreak(lineEndingText(reader.buffer.lineEnding()));
    state.editEach(Buffer::EditKind::Other, [&](const Cursor& c) -> TextState::CursorEdit {
        size_t start = c.start();
        size_t line = reader.rope.lineOf(start);
        TextKind kind = reader.kindAt(start);
        if (reader.buffer.lineIndentEnd(line) > start || kind == TextKind::String || kind == TextKind::Escape)
        {
            return {start, c.end(), lineBreak + reader.indentText(line, start)};
        }
        std::string level = reader.levelAfter(start);
        size_t next = reader.skipBlanks(c.end());
        const LanguagePair* closed = isCode(kind) ? reader.closedBy(reader.at(next)) : nullptr;
        if (closed)
        {
            std::optional<size_t> opener =
                openBracketBefore(reader.buffer, highlighter, start, {closed, 1}, mostText).found;
            std::string outer = opener ? reader.levelOf(*opener) : level;
            if (opener && reader.skipBlanks(*opener + 1) >= start && reader.rope.lineOf(*opener) == line)
            {
                size_t caret = lineBreak.size() + level.size();
                return {start, next, lineBreak + level + lineBreak + outer, Cursor{caret, caret, std::nullopt}};
            }
            // An added one stays behind what's still to be typed.
            level = state.isAddedCloser(next) ? level : outer;
        }
        return {start, next, lineBreak + level};
    });
}

void pasteText(TextState& state, Highlighter& highlighter, std::string_view text)
{
    std::vector<TextRange> pasted = state.paste(text);
    const Language* language = highlighter.language();
    if (!language || language->pairs.empty() || text.size() > mostText)
    {
        return;
    }
    Reader reader(state, highlighter);
    LineEdits edits;
    std::optional<size_t> lastLine; // of the texts before
    for (const TextRange& range : pasted)
    {
        if (lastLine != reader.rope.lineOf(range.start))
        {
            addPastedLines(edits, reader, range);
        }
        lastLine = reader.rope.lineOf(range.end);
    }
    edits.apply(state);
}

void indent(TextState& state)
{
    const buffer::Rope& rope = state.buffer().text();
    bool isOverLines = std::ranges::any_of(state.cursors(), [&](const Cursor& cursor) {
        return rope.lineOf(cursor.start()) != rope.lineOf(cursor.end());
    });
    isOverLines ? indentBy(state, true) : state.insertTab();
}

void outdent(TextState& state)
{
    indentBy(state, false);
}

void toggleComment(TextState& state, Highlighter& highlighter)
{
    const Language* language = highlighter.language();
    if (!language || (language->lineComment.empty() && language->blockCommentStart.empty()))
    {
        return;
    }
    const Buffer& buffer = state.buffer();
    std::vector<size_t> lines = linesOf(state);
    std::erase_if(lines, [&](size_t line) { return buffer.lineIndentEnd(line) == buffer.lineContentEnd(line); });
    bool byLine = !language->lineComment.empty();
    if (lines.empty())
    {
        // Nothing there yet: a comment to write in.
        std::string open = (byLine ? language->lineComment : language->blockCommentStart) + " ";
        std::string all = open + (byLine ? "" : " " + language->blockCommentEnd);
        state.editEach(Buffer::EditKind::Other, [&](const Cursor& c) -> TextState::CursorEdit {
            return {c.start(), c.end(), all, Cursor{open.size(), open.size(), std::nullopt}};
        });
        return;
    }
    LineEdits edits;
    byLine ? toggleLineComments(edits, buffer, lines, language->lineComment)
           : toggleBlockComments(edits, state, lines, *language);
    edits.apply(state);
}

} // namespace osmium::editor
