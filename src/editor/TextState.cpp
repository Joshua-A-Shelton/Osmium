#include "editor/TextState.h"

#include <algorithm>
#include <utility>

namespace osmium::editor {

TextState::TextState(Buffer& buffer) : target(buffer)
{
    target.textStates.push_back(this);
}

TextState::TextState(const TextState& other)
    : scroll(other.scroll), target(other.target), cursorState(other.cursorState)
{
    target.textStates.push_back(this);
}

TextState::~TextState()
{
    target.endGroup(*this);
    std::erase(target.textStates, this);
}

// --- Cursors ------------------------------------------------------------------

void TextState::normalize()
{
    // Sort, carrying which one is primary along.
    std::vector<std::pair<Cursor, bool>> sorted;
    for (size_t i = 0; i < cursorState.cursors.size(); ++i)
    {
        sorted.emplace_back(cursorState.cursors[i], i == cursorState.primary);
    }
    std::stable_sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) {
        return a.first.start() < b.first.start() || (a.first.start() == b.first.start() && a.first.end() < b.first.end());
    });
    std::vector<std::pair<Cursor, bool>> merged;
    for (const auto& [cursor, isPrimary] : sorted)
    {
        if (!merged.empty())
        {
            Cursor& last = merged.back().first;
            // Overlapping selections, or two carets in one place, become one
            // cursor covering both.
            if (cursor.start() < last.end() || cursor.start() == last.start())
            {
                size_t start = last.start();
                size_t end = std::max(last.end(), cursor.end());
                bool backwards = last.head < last.anchor && cursor.head < cursor.anchor;
                last.anchor = backwards ? end : start;
                last.head = backwards ? start : end;
                if (isPrimary)
                {
                    last.goalColumn = cursor.goalColumn;
                }
                merged.back().second = merged.back().second || isPrimary;
                continue;
            }
        }
        merged.emplace_back(cursor, isPrimary);
    }
    cursorState.cursors.clear();
    cursorState.primary = 0;
    for (size_t i = 0; i < merged.size(); ++i)
    {
        cursorState.cursors.push_back(merged[i].first);
        if (merged[i].second)
        {
            cursorState.primary = i;
        }
    }
}

void TextState::moveEach(bool extend, const std::function<size_t(const Cursor&)>& to, bool keepGoal)
{
    target.endGroup(*this);
    for (Cursor& cursor : cursorState.cursors)
    {
        cursor.head = to(cursor);
        if (!extend)
        {
            cursor.anchor = cursor.head;
        }
        if (!keepGoal)
        {
            cursor.goalColumn.reset();
        }
    }
    normalize();
}

void TextState::moveLeft(bool extend)
{
    moveEach(extend, [&](const Cursor& c) {
        return c.hasSelection() && !extend ? c.start() : target.previousBoundary(c.head);
    });
}

void TextState::moveRight(bool extend)
{
    moveEach(extend, [&](const Cursor& c) {
        return c.hasSelection() && !extend ? c.end() : target.nextBoundary(c.head);
    });
}

void TextState::moveWordLeft(bool extend)
{
    moveEach(extend, [&](const Cursor& c) { return target.wordLeft(c.head); });
}

void TextState::moveWordRight(bool extend)
{
    moveEach(extend, [&](const Cursor& c) { return target.wordRight(c.head); });
}

void TextState::moveLines(long lines, bool extend)
{
    long lastLine = static_cast<long>(target.text().lineCount()) - 1;
    target.endGroup(*this);
    for (Cursor& cursor : cursorState.cursors)
    {
        size_t goal = cursor.goalColumn.value_or(target.columnOf(cursor.head));
        long toLine = static_cast<long>(target.text().lineOf(cursor.head)) + lines;
        if (toLine < 0)
        {
            cursor.head = 0; // past the first line: to the very start
        }
        else if (toLine > lastLine)
        {
            cursor.head = target.text().size(); // past the last: to the very end
        }
        else
        {
            cursor.head = target.offsetAtColumn(static_cast<size_t>(toLine), static_cast<double>(goal));
        }
        if (!extend)
        {
            cursor.anchor = cursor.head;
        }
        cursor.goalColumn = goal;
    }
    normalize();
}

void TextState::moveLineStart(bool extend)
{
    moveEach(extend, [&](const Cursor& c) {
        size_t line = target.text().lineOf(c.head);
        size_t indentEnd = target.lineIndentEnd(line);
        return c.head == indentEnd ? target.text().lineStart(line) : indentEnd;
    });
}

void TextState::moveLineEnd(bool extend)
{
    moveEach(extend, [&](const Cursor& c) { return target.lineContentEnd(target.text().lineOf(c.head)); });
}

void TextState::moveToStart(bool extend)
{
    moveEach(extend, [](const Cursor&) { return size_t{0}; });
}

void TextState::moveToEnd(bool extend)
{
    moveEach(extend, [&](const Cursor&) { return target.text().size(); });
}

void TextState::selectAll()
{
    setSelection(0, target.text().size());
}

void TextState::setCursor(size_t offset, bool extend)
{
    target.endGroup(*this);
    offset = std::min(offset, target.text().size());
    Cursor cursor = primaryCursor();
    cursor.head = offset;
    if (!extend)
    {
        cursor.anchor = offset;
    }
    cursor.goalColumn.reset();
    cursorState.cursors = {cursor};
    cursorState.primary = 0;
}

void TextState::setSelection(size_t anchor, size_t head)
{
    target.endGroup(*this);
    size_t size = target.text().size();
    cursorState.cursors = {Cursor{std::min(head, size), std::min(anchor, size), std::nullopt}};
    cursorState.primary = 0;
}

void TextState::addCursor(size_t offset)
{
    target.endGroup(*this);
    offset = std::min(offset, target.text().size());
    cursorState.cursors.push_back(Cursor{offset, offset, std::nullopt});
    cursorState.primary = cursorState.cursors.size() - 1;
    normalize();
}

void TextState::addCursorOnLine(size_t line)
{
    size_t goal = primaryCursor().goalColumn.value_or(target.columnOf(primaryCursor().head));
    addCursor(target.offsetAtColumn(line, static_cast<double>(goal)));
    // The new cursor is now the primary one. It takes the goal over, so the
    // next one added isn't held to a shorter line's end.
    cursorState.cursors[cursorState.primary].goalColumn = goal;
}

void TextState::addCursorAbove()
{
    size_t line = target.text().lineOf(cursorState.cursors.front().head);
    if (line > 0)
    {
        addCursorOnLine(line - 1);
    }
}

void TextState::addCursorBelow()
{
    size_t line = target.text().lineOf(cursorState.cursors.back().head);
    if (line + 1 < target.text().lineCount())
    {
        addCursorOnLine(line + 1);
    }
}

void TextState::keepPrimaryCursor()
{
    target.endGroup(*this);
    cursorState.cursors = {primaryCursor()};
    cursorState.primary = 0;
}

// --- Editing ------------------------------------------------------------------

void TextState::insert(std::string_view text, Buffer::EditKind kind, bool spread)
{
    std::string normalized = target.normalizeLineBreaks(text);
    // One line per cursor: split it out among them.
    std::vector<std::string> pieces;
    if (spread && cursorState.cursors.size() > 1)
    {
        std::string_view lineBreak = lineEndingText(target.lineEnding());
        std::string_view rest = normalized;
        if (rest.ends_with(lineBreak))
        {
            rest.remove_suffix(lineBreak.size());
        }
        size_t at = 0;
        while (true)
        {
            size_t next = rest.find(lineBreak, at);
            pieces.emplace_back(rest.substr(at, next == std::string_view::npos ? std::string_view::npos : next - at));
            if (next == std::string_view::npos)
            {
                break;
            }
            at = next + lineBreak.size();
        }
        if (pieces.size() != cursorState.cursors.size())
        {
            pieces.clear();
        }
    }
    std::vector<Buffer::Edit> edits;
    for (size_t i = 0; i < cursorState.cursors.size(); ++i)
    {
        const Cursor& c = cursorState.cursors[i];
        edits.push_back(Buffer::Edit{c.start(), c.end(), pieces.empty() ? normalized : pieces[i],
                                     i == cursorState.primary});
    }
    target.apply(*this, std::move(edits), kind);
}

void TextState::type(std::string_view text)
{
    insert(text, Buffer::EditKind::Typing, false);
}

void TextState::paste(std::string_view text)
{
    target.endGroup(*this);
    insert(text, Buffer::EditKind::Other, true);
}

void TextState::newline()
{
    target.endGroup(*this);
    std::vector<Buffer::Edit> edits;
    for (size_t i = 0; i < cursorState.cursors.size(); ++i)
    {
        const Cursor& c = cursorState.cursors[i];
        size_t line = target.text().lineOf(c.start());
        // The new line starts with this line's indentation (only as much of
        // it as lies before the cursor).
        size_t indentEnd = std::min(target.lineIndentEnd(line), c.start());
        std::string text(lineEndingText(target.lineEnding()));
        text += target.text().text(target.text().lineStart(line), indentEnd);
        edits.push_back(Buffer::Edit{c.start(), c.end(), std::move(text), i == cursorState.primary});
    }
    target.apply(*this, std::move(edits), Buffer::EditKind::Other);
    target.endGroup(*this);
}

void TextState::insertTab()
{
    std::vector<Buffer::Edit> edits;
    for (size_t i = 0; i < cursorState.cursors.size(); ++i)
    {
        const Cursor& c = cursorState.cursors[i];
        size_t column = target.columnOf(c.start());
        size_t width = target.tabWidth();
        edits.push_back(Buffer::Edit{c.start(), c.end(), std::string(width - column % width, ' '),
                                     i == cursorState.primary});
    }
    target.apply(*this, std::move(edits), Buffer::EditKind::Typing);
}

void TextState::deleteRanges(const std::function<TextRange(const Cursor&)>& range)
{
    std::vector<Buffer::Edit> edits;
    for (size_t i = 0; i < cursorState.cursors.size(); ++i)
    {
        const Cursor& c = cursorState.cursors[i];
        TextRange r = c.hasSelection() ? TextRange{c.start(), c.end()} : range(c);
        edits.push_back(Buffer::Edit{r.start, r.end, {}, i == cursorState.primary});
    }
    std::sort(edits.begin(), edits.end(), [](const Buffer::Edit& a, const Buffer::Edit& b) { return a.start < b.start; });
    target.apply(*this, std::move(edits), Buffer::EditKind::Deleting);
}

void TextState::deleteBackward()
{
    deleteRanges([&](const Cursor& c) { return TextRange{target.previousBoundary(c.head), c.head}; });
}

void TextState::deleteForward()
{
    deleteRanges([&](const Cursor& c) { return TextRange{c.head, target.nextBoundary(c.head)}; });
}

void TextState::deleteWordBackward()
{
    deleteRanges([&](const Cursor& c) { return TextRange{target.wordLeft(c.head), c.head}; });
}

void TextState::deleteWordForward()
{
    deleteRanges([&](const Cursor& c) { return TextRange{c.head, target.wordRight(c.head)}; });
}

void TextState::deleteSelections()
{
    target.endGroup(*this);
    deleteRanges([](const Cursor& c) { return TextRange{c.head, c.head}; });
    target.endGroup(*this);
}

std::string TextState::selectedText() const
{
    std::string out;
    bool first = true;
    for (const Cursor& c : cursorState.cursors)
    {
        if (!c.hasSelection())
        {
            continue;
        }
        if (!first)
        {
            out += lineEndingText(target.lineEnding());
        }
        target.text().appendText(c.start(), c.end(), out);
        first = false;
    }
    return out;
}

// --- Undo ---------------------------------------------------------------------

bool TextState::undo()
{
    return target.undo(*this);
}

bool TextState::redo()
{
    return target.redo(*this);
}

// --- Edits made in other tabs ---------------------------------------------------

namespace {

// The place in `to` with the same line and column (in bytes) as `position`
// has in `from`, or the nearest there is.
size_t samePlace(std::string_view from, size_t position, std::string_view to)
{
    size_t lineStart = 0;
    for (size_t at = from.find('\n'); at < position; at = from.find('\n', at + 1))
    {
        size_t next = to.find('\n', lineStart);
        if (next == std::string_view::npos)
        {
            return to.size(); // it has fewer lines
        }
        lineStart = next + 1;
    }
    size_t before = from.substr(0, position).rfind('\n');
    size_t column = before == std::string_view::npos ? position : position - before - 1;
    return std::min(lineStart + column, std::min(to.find('\n', lineStart), to.size()));
}

} // namespace

void TextState::replaceAll(std::span<const TextRange> ranges, const buffer::Replacer& replacer)
{
    const buffer::Rope before = target.text(); // it's all made from that
    target.replaceAll(*this, ranges, [&](size_t index) {
        return std::string(target.normalizeLineBreaks(replacer.textFor(before, ranges[index])));
    });
}

void TextState::watch(TextWatcher& watcher)
{
    target.watchers.push_back(&watcher);
}

void TextState::unwatch(TextWatcher& watcher)
{
    std::erase(target.watchers, &watcher);
}

void TextState::shift(size_t offset, std::string_view removed, std::string_view inserted, bool rewritten)
{
    size_t removedEnd = offset + removed.size();
    // `follows`: at an insertion, whether to go after the new text.
    auto shifted = [&](size_t position, bool follows) {
        if (position < offset || (position == offset && !(removed.empty() && follows)))
        {
            return position;
        }
        if (position >= removedEnd)
        {
            return position - removed.size() + inserted.size();
        }
        // Its text is gone.
        return rewritten ? offset + samePlace(removed, position - offset, inserted) : offset;
    };
    for (Cursor& cursor : cursorState.cursors)
    {
        // Text inserted at either end of a selection doesn't join it.
        size_t start = shifted(cursor.start(), cursor.hasSelection());
        size_t end = std::max(start, shifted(cursor.end(), false));
        bool backwards = cursor.head < cursor.anchor;
        cursor = Cursor{backwards ? start : end, backwards ? end : start, std::nullopt};
    }

    // The same line stays at the top of the view.
    double line = static_cast<double>(target.text().lineOf(offset));
    double removedLines = static_cast<double>(std::ranges::count(removed, '\n'));
    double insertedLines = static_cast<double>(std::ranges::count(inserted, '\n'));
    if (scroll.line >= line + removedLines + 1)
    {
        scroll.line += insertedLines - removedLines;
    }
    else if (scroll.line >= line + 1)
    {
        // It was in the removed lines.
        scroll.line = rewritten ? std::min(scroll.line, line + insertedLines) : line;
    }
}

} // namespace osmium::editor
