#include "editor/TextState.h"

#include <algorithm>
#include <utility>

namespace osmium::editor {

TextState::TextState(Buffer& buffer) : target(buffer)
{
    target.textStates.push_back(this);
}

TextState::TextState(const TextState& other)
    : scroll(other.scroll), target(other.target), cursorState(other.cursorState), columns(other.columns), closers(other.closers)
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

// --- Column selection -----------------------------------------------------------

const TextState::Columns* TextState::currentColumns() const
{
    bool isIt = columns && columns->version == target.version() && columns->count == cursorState.cursors.size() &&
                columns->first == cursorState.cursors.front() && columns->last == cursorState.cursors.back();
    return isIt ? &*columns : nullptr;
}

std::optional<LineColumn> TextState::columnsHead() const
{
    const Columns* current = currentColumns();
    return current ? std::optional(current->head) : std::nullopt;
}

void TextState::selectColumns(LineColumn anchor, LineColumn head)
{
    target.endGroup(*this);
    size_t lastLine = target.text().lineCount() - 1;
    anchor.line = std::min(anchor.line, lastLine);
    head.line = std::min(head.line, lastLine);
    size_t left = std::min(anchor.column, head.column);
    auto offsetAt = [&](size_t line, size_t column) { return target.offsetAtColumn(line, static_cast<double>(column)); };
    std::vector<Cursor> cursors;
    for (size_t line = std::min(anchor.line, head.line); line <= std::max(anchor.line, head.line); ++line)
    {
        if (target.columnOf(target.lineContentEnd(line)) >= left)
        {
            cursors.push_back({offsetAt(line, head.column), offsetAt(line, anchor.column), std::nullopt});
        }
    }
    if (cursors.empty())
    {
        size_t end = target.lineContentEnd(head.line);
        cursors.push_back({end, end, std::nullopt});
    }
    cursorState.primary = head.line < anchor.line ? 0 : cursors.size() - 1;
    cursorState.cursors = std::move(cursors);
    columns = Columns{anchor, head, target.version(), cursorState.cursors.size(), cursorState.cursors.front(),
                      cursorState.cursors.back()};
}

void TextState::growColumns(long lines, long columnCount)
{
    auto placeOf = [&](size_t offset) { return LineColumn{target.text().lineOf(offset), target.columnOf(offset)}; };
    const Columns* current = currentColumns();
    LineColumn anchor = current ? current->anchor : placeOf(primaryCursor().anchor);
    LineColumn head = current ? current->head : placeOf(primaryCursor().head);
    auto moved = [](size_t from, long by, size_t most) {
        return static_cast<size_t>(std::clamp(static_cast<long>(from) + by, 0L, static_cast<long>(most)));
    };
    head.line = moved(head.line, lines, target.text().lineCount() - 1);
    if (columnCount != 0)
    {
        // Not past the longest of the lines, as there'd be nothing to see.
        size_t longest = anchor.column;
        for (size_t line = std::min(anchor.line, head.line); line <= std::max(anchor.line, head.line); ++line)
        {
            longest = std::max(longest, target.columnOf(target.lineContentEnd(line)));
        }
        head.column = moved(std::min(head.column, longest), columnCount, longest);
    }
    selectColumns(anchor, head);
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

std::vector<TextRange> TextState::paste(std::string_view text)
{
    target.endGroup(*this);
    // Each text's start is what the edits before it moved it to; its end is
    // where the cursor is left.
    std::vector<size_t> between; // how much text is before each, after the last one
    size_t replacedEnd = 0;
    for (const Cursor& c : cursorState.cursors)
    {
        between.push_back(c.start() - replacedEnd);
        replacedEnd = c.end();
    }
    insert(text, Buffer::EditKind::Other, true);
    std::vector<TextRange> pasted;
    size_t before = 0; // where the last one ended
    for (size_t i = 0; i < cursorState.cursors.size() && i < between.size(); ++i)
    {
        size_t end = cursorState.cursors[i].head;
        pasted.push_back({std::min(before + between[i], end), end});
        before = end;
    }
    return pasted;
}

void TextState::pasteColumns(std::string_view text)
{
    std::vector<std::string> rows;
    std::string withoutEmpty;
    size_t filled = 0; // rows that aren't empty
    size_t width = 0;
    while (true)
    {
        size_t end = std::min(text.find('\n'), text.size());
        std::string_view row = text.substr(0, end);
        row.remove_suffix(row.ends_with('\r') ? 1 : 0);
        rows.emplace_back(row);
        width = std::max(width, columnsOf(row, target.tabWidth()));
        if (!row.empty())
        {
            withoutEmpty += (filled++ > 0 ? "\n" : "") + rows.back();
        }
        if (end == text.size())
        {
            break;
        }
        text.remove_prefix(end + 1);
    }
    if (cursorState.cursors.size() > 1 || filled == 0)
    {
        std::string all;
        for (size_t i = 0; i < rows.size(); ++i)
        {
            all += (i > 0 ? "\n" : "") + rows[i];
        }
        paste(filled == cursorState.cursors.size() ? withoutEmpty : all);
        return;
    }

    bool replaces = primaryCursor().hasSelection();
    deleteSelections();
    const std::string lineBreak(lineEndingText(target.lineEnding()));
    size_t firstLine = target.text().lineOf(primaryCursor().head);
    size_t column = target.columnOf(primaryCursor().head);
    std::vector<Buffer::Edit> edits;
    for (size_t i = 0; i < rows.size(); ++i)
    {
        std::string& row = rows[i];
        size_t line = firstLine + i;
        bool isNew = line >= target.text().lineCount();
        size_t offset = isNew ? target.text().size() : target.offsetAtColumn(line, static_cast<double>(column));
        size_t before = isNew ? 0 : target.columnOf(offset);
        if (!isNew && offset < target.lineContentEnd(line))
        {
            row.append(width - columnsOf(row, target.tabWidth()), ' '); // what follows stays in one column
        }
        else if (!row.empty())
        {
            row.insert(0, column - std::min(before, column), ' ');
        }
        edits.push_back({offset, offset, (isNew ? lineBreak : "") + row, i + 1 == rows.size()});
    }
    target.apply(*this, std::move(edits), Buffer::EditKind::Other);
    // One cursor, after the last line.
    cursorState = {{primaryCursor()}, 0};
    target.finishPaste(*this, replaces);
}

void TextState::editEach(Buffer::EditKind kind, const std::function<CursorEdit(const Cursor&)>& edit)
{
    std::vector<Buffer::Edit> edits;
    for (size_t i = 0; i < cursorState.cursors.size(); ++i)
    {
        CursorEdit one = edit(cursorState.cursors[i]);
        edits.push_back({one.start, one.end, std::move(one.text), i == cursorState.primary, one.cursor});
    }
    std::ranges::stable_sort(edits, {}, &Buffer::Edit::start);
    target.apply(*this, std::move(edits), kind);
}

void TextState::editWithOthers(std::span<const Replacement> others, const std::function<CursorEdit(const Cursor&)>& edit)
{
    std::vector<TextRange> ranges;
    for (const Replacement& other : others)
    {
        ranges.push_back({other.start, other.end});
    }
    replaceAll(ranges, [&](size_t index) { return target.normalizeLineBreaks(others[index].text); });
    uint64_t before = target.version();
    editEach(Buffer::EditKind::Other, edit);
    if (!others.empty() && target.version() != before)
    {
        target.finishPaste(*this, true);
    }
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
        Indentation indentation = target.indentation();
        size_t spaces = indentation.width - column % indentation.width;
        edits.push_back(Buffer::Edit{c.start(), c.end(), indentation.tabs ? "\t" : std::string(spaces, ' '),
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
    const Columns* current = currentColumns();
    bool isAny = std::ranges::any_of(cursorState.cursors, &Cursor::hasSelection);
    size_t line = current ? std::min(current->anchor.line, current->head.line) : 0; // of the next one
    for (const Cursor& c : cursorState.cursors)
    {
        if (current && isAny)
        {
            // An empty line for each without a cursor.
            for (size_t its = target.text().lineOf(c.start()); line < its; ++line)
            {
                out += lineEndingText(target.lineEnding());
            }
            target.text().appendText(c.start(), c.end(), out);
            continue;
        }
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

void TextState::replaceAll(std::span<const TextRange> ranges, const std::function<std::string(size_t index)>& textFor)
{
    target.replaceAll(*this, ranges, textFor);
}

// --- Closing brackets and quotes that weren't typed ------------------------------

void TextState::addCloser(size_t offset)
{
    constexpr size_t most = 100; // older ones are typed over, or forgotten
    if (closers.size() == most)
    {
        closers.erase(closers.begin());
    }
    closers.push_back(offset);
}

bool TextState::isAddedCloser(size_t offset) const
{
    return std::ranges::contains(closers, offset);
}

void TextState::stepOverClosers()
{
    for (Cursor& cursor : cursorState.cursors)
    {
        std::erase(closers, cursor.head);
        ++cursor.head;
        cursor = Cursor{cursor.head, cursor.head, std::nullopt};
    }
    normalize();
}

void TextState::shiftClosers(size_t offset, size_t removed, size_t inserted)
{
    std::erase_if(closers, [&](size_t closer) { return closer >= offset && closer < offset + removed; });
    for (size_t& closer : closers)
    {
        closer += closer >= offset ? inserted - removed : 0; // unsigned, but it comes out right
    }
}

void TextState::watch(TextWatcher& watcher)
{
    target.watch(watcher);
}

void TextState::unwatch(TextWatcher& watcher)
{
    target.unwatch(watcher);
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
