#include "editor/Buffer.h"

#include "core/Utf8.h"

#include <algorithm>
#include <cmath>

namespace osmium::editor {

namespace {

// How typing is grouped for undo (spec §7): a pause this long starts a new
// group.
constexpr std::chrono::milliseconds typingPause{1000};

enum class CharClass
{
    Blank,   // spaces and tabs
    Newline, // '\r', '\n'
    Word,    // letters, digits, '_', and anything beyond ASCII
    Punctuation,
};

CharClass classify(char32_t c)
{
    if (c == U' ' || c == U'\t' || c == U' ')
    {
        return CharClass::Blank;
    }
    if (c == U'\n' || c == U'\r')
    {
        return CharClass::Newline;
    }
    if ((c >= U'a' && c <= U'z') || (c >= U'A' && c <= U'Z') || (c >= U'0' && c <= U'9') || c == U'_')
    {
        return CharClass::Word;
    }
    if (c < 0x80 || c == replacementCharacter)
    {
        return CharClass::Punctuation;
    }
    return CharClass::Word; // letters of other scripts, for the most part
}

} // namespace

Buffer::Buffer(Document document, size_t tabWidth, Clock clockFunction)
    : rope(std::move(document.text)), filePath(std::move(document.path)), ending(document.lineEnding),
      tabs(tabWidth), widest(document.widestLine), clock(std::move(clockFunction))
{
}

void Buffer::setTabWidth(size_t columns)
{
    if (columns == tabs)
    {
        return;
    }
    tabs = columns;
    widest = 0;
    for (size_t line = 0; line < rope.lineCount(); ++line)
    {
        widest = std::max(widest, columnsOf(rope.text(rope.lineStart(line), lineContentEnd(line)), tabs));
    }
    for (Cursor& cursor : cursorList)
    {
        cursor.goalColumn.reset();
    }
}

// --- Lines, columns and characters -------------------------------------------

size_t Buffer::lineContentEnd(size_t line) const
{
    size_t start = rope.lineStart(line);
    size_t end = rope.lineEnd(line);
    if (end < rope.size() && end > start && rope.text(end - 1, end) == "\r")
    {
        return end - 1; // a CRLF line: its '\r' is part of the break
    }
    return end;
}

size_t Buffer::columnOf(size_t offset) const
{
    offset = std::min(offset, rope.size());
    size_t start = rope.lineStart(rope.lineOf(offset));
    return columnsOf(rope.text(start, offset), tabs);
}

size_t Buffer::offsetAtColumn(size_t line, double column) const
{
    size_t start = rope.lineStart(line);
    size_t end = lineContentEnd(line);
    std::string text = rope.text(start, end);
    size_t offset = 0;
    size_t at = 0; // the column `offset` is at
    while (offset < text.size())
    {
        size_t before = offset;
        LineCharacter placed = nextCharacter(text, offset, at, tabs);
        double middle = static_cast<double>(placed.column) + static_cast<double>(placed.width) / 2.0;
        if (column <= middle)
        {
            return start + before; // nearer this character's start than its end
        }
        at += placed.width;
    }
    return end;
}

size_t Buffer::nextBoundary(size_t offset) const
{
    if (offset >= rope.size())
    {
        return rope.size();
    }
    std::string window = rope.text(offset, std::min(rope.size(), offset + 4));
    if (window.starts_with("\r\n"))
    {
        return offset + 2;
    }
    size_t step = 0;
    decodeUtf8(window, step);
    return offset + step;
}

size_t Buffer::previousBoundary(size_t offset) const
{
    offset = std::min(offset, rope.size());
    if (offset == 0)
    {
        return 0;
    }
    std::string window = rope.text(offset >= 4 ? offset - 4 : 0, offset);
    if (window.ends_with("\r\n"))
    {
        return offset - 2;
    }
    // Back up to the byte that starts a sequence, then check that the
    // sequence really ends here; if not, the byte before is invalid on its
    // own (one U+FFFD).
    for (size_t back = 1; back <= window.size(); ++back)
    {
        uint8_t byte = static_cast<uint8_t>(window[window.size() - back]);
        if ((byte & 0xC0) != 0x80)
        {
            size_t at = window.size() - back;
            decodeUtf8(window, at);
            return at == window.size() ? offset - back : offset - 1;
        }
    }
    return offset - 1;
}

char32_t Buffer::characterAt(size_t offset) const
{
    if (offset >= rope.size())
    {
        return 0;
    }
    std::string window = rope.text(offset, std::min(rope.size(), offset + 4));
    size_t at = 0;
    return decodeUtf8(window, at);
}

char32_t Buffer::characterBefore(size_t offset) const
{
    if (offset == 0)
    {
        return 0;
    }
    return characterAt(previousBoundary(offset));
}

size_t Buffer::wordRight(size_t offset) const
{
    size_t size = rope.size();
    if (offset >= size)
    {
        return size;
    }
    if (classify(characterAt(offset)) == CharClass::Newline)
    {
        return nextBoundary(offset); // at a line's end: onto the next line
    }
    while (offset < size && classify(characterAt(offset)) == CharClass::Blank)
    {
        offset = nextBoundary(offset);
    }
    if (offset >= size)
    {
        return size;
    }
    CharClass run = classify(characterAt(offset));
    if (run == CharClass::Newline)
    {
        return offset; // only blanks were left on the line
    }
    while (offset < size && classify(characterAt(offset)) == run)
    {
        offset = nextBoundary(offset);
    }
    return offset;
}

size_t Buffer::wordLeft(size_t offset) const
{
    if (offset == 0)
    {
        return 0;
    }
    if (classify(characterBefore(offset)) == CharClass::Newline)
    {
        return previousBoundary(offset); // at a line's start: onto the line above
    }
    while (offset > 0 && classify(characterBefore(offset)) == CharClass::Blank)
    {
        offset = previousBoundary(offset);
    }
    if (offset == 0)
    {
        return 0;
    }
    CharClass run = classify(characterBefore(offset));
    if (run == CharClass::Newline)
    {
        return offset;
    }
    while (offset > 0 && classify(characterBefore(offset)) == run)
    {
        offset = previousBoundary(offset);
    }
    return offset;
}

TextRange Buffer::wordRangeAt(size_t offset) const
{
    offset = std::min(offset, rope.size());
    size_t line = rope.lineOf(offset);
    size_t lineStart = rope.lineStart(line);
    size_t lineEnd = lineContentEnd(line);
    if (lineStart == lineEnd)
    {
        return {offset, offset};
    }
    // The run under the click; at the end of a line, the one before it.
    size_t at = offset < lineEnd ? offset : previousBoundary(offset);
    CharClass run = classify(characterAt(at));
    size_t start = at;
    while (start > lineStart && classify(characterBefore(start)) == run)
    {
        start = previousBoundary(start);
    }
    size_t end = at;
    while (end < lineEnd && classify(characterAt(end)) == run)
    {
        end = nextBoundary(end);
    }
    return {start, end};
}

TextRange Buffer::lineRangeAt(size_t offset) const
{
    size_t line = rope.lineOf(std::min(offset, rope.size()));
    size_t end = line + 1 < rope.lineCount() ? rope.lineStart(line + 1) : rope.size();
    return {rope.lineStart(line), end};
}

size_t Buffer::lineIndentEnd(size_t line) const
{
    size_t offset = rope.lineStart(line);
    size_t end = lineContentEnd(line);
    while (offset < end && classify(characterAt(offset)) == CharClass::Blank)
    {
        offset = nextBoundary(offset);
    }
    return offset;
}

// --- Cursors ------------------------------------------------------------------

void Buffer::normalize()
{
    // Sort, carrying which one is primary along.
    std::vector<std::pair<Cursor, bool>> sorted;
    for (size_t i = 0; i < cursorList.size(); ++i)
    {
        sorted.emplace_back(cursorList[i], i == primary);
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
    cursorList.clear();
    primary = 0;
    for (size_t i = 0; i < merged.size(); ++i)
    {
        cursorList.push_back(merged[i].first);
        if (merged[i].second)
        {
            primary = i;
        }
    }
}

void Buffer::moveEach(bool extend, const std::function<size_t(const Cursor&)>& to, bool keepGoal)
{
    endGroup();
    for (Cursor& cursor : cursorList)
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

void Buffer::moveLeft(bool extend)
{
    moveEach(extend, [&](const Cursor& c) {
        return c.hasSelection() && !extend ? c.start() : previousBoundary(c.head);
    });
}

void Buffer::moveRight(bool extend)
{
    moveEach(extend, [&](const Cursor& c) {
        return c.hasSelection() && !extend ? c.end() : nextBoundary(c.head);
    });
}

void Buffer::moveWordLeft(bool extend)
{
    moveEach(extend, [&](const Cursor& c) { return wordLeft(c.head); });
}

void Buffer::moveWordRight(bool extend)
{
    moveEach(extend, [&](const Cursor& c) { return wordRight(c.head); });
}

void Buffer::moveLines(long lines, bool extend)
{
    long lastLine = static_cast<long>(rope.lineCount()) - 1;
    endGroup();
    for (Cursor& cursor : cursorList)
    {
        size_t goal = cursor.goalColumn.value_or(columnOf(cursor.head));
        long target = static_cast<long>(rope.lineOf(cursor.head)) + lines;
        if (target < 0)
        {
            cursor.head = 0; // past the first line: to the very start
        }
        else if (target > lastLine)
        {
            cursor.head = rope.size(); // past the last: to the very end
        }
        else
        {
            cursor.head = offsetAtColumn(static_cast<size_t>(target), static_cast<double>(goal));
        }
        if (!extend)
        {
            cursor.anchor = cursor.head;
        }
        cursor.goalColumn = goal;
    }
    normalize();
}

void Buffer::moveLineStart(bool extend)
{
    moveEach(extend, [&](const Cursor& c) {
        size_t line = rope.lineOf(c.head);
        size_t indentEnd = lineIndentEnd(line);
        return c.head == indentEnd ? rope.lineStart(line) : indentEnd;
    });
}

void Buffer::moveLineEnd(bool extend)
{
    moveEach(extend, [&](const Cursor& c) { return lineContentEnd(rope.lineOf(c.head)); });
}

void Buffer::moveToStart(bool extend)
{
    moveEach(extend, [](const Cursor&) { return size_t{0}; });
}

void Buffer::moveToEnd(bool extend)
{
    moveEach(extend, [&](const Cursor&) { return rope.size(); });
}

void Buffer::selectAll()
{
    setSelection(0, rope.size());
}

void Buffer::setCursor(size_t offset, bool extend)
{
    endGroup();
    offset = std::min(offset, rope.size());
    Cursor cursor = primaryCursor();
    cursor.head = offset;
    if (!extend)
    {
        cursor.anchor = offset;
    }
    cursor.goalColumn.reset();
    cursorList = {cursor};
    primary = 0;
}

void Buffer::setSelection(size_t anchor, size_t head)
{
    endGroup();
    cursorList = {Cursor{std::min(head, rope.size()), std::min(anchor, rope.size()), std::nullopt}};
    primary = 0;
}

void Buffer::addCursor(size_t offset)
{
    endGroup();
    offset = std::min(offset, rope.size());
    cursorList.push_back(Cursor{offset, offset, std::nullopt});
    primary = cursorList.size() - 1;
    normalize();
}

void Buffer::addCursorOnLine(size_t line)
{
    size_t goal = primaryCursor().goalColumn.value_or(columnOf(primaryCursor().head));
    addCursor(offsetAtColumn(line, static_cast<double>(goal)));
    // The new cursor is now the primary one. It takes the goal over, so the
    // next one added isn't held to a shorter line's end.
    cursorList[primary].goalColumn = goal;
}

void Buffer::addCursorAbove()
{
    size_t line = rope.lineOf(cursorList.front().head);
    if (line > 0)
    {
        addCursorOnLine(line - 1);
    }
}

void Buffer::addCursorBelow()
{
    size_t line = rope.lineOf(cursorList.back().head);
    if (line + 1 < rope.lineCount())
    {
        addCursorOnLine(line + 1);
    }
}

void Buffer::keepPrimaryCursor()
{
    endGroup();
    cursorList = {primaryCursor()};
    primary = 0;
}

// --- Editing ------------------------------------------------------------------

std::string Buffer::normalizeLineBreaks(std::string_view text) const
{
    std::string_view lineBreak = lineEndingText(ending);
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i)
    {
        if (text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n')
        {
            continue; // the '\n' that follows adds the break
        }
        if (text[i] == '\n')
        {
            out += lineBreak;
        }
        else
        {
            out += text[i];
        }
    }
    return out;
}

void Buffer::growWidest(size_t start, size_t end)
{
    size_t first = rope.lineOf(start);
    size_t last = rope.lineOf(end);
    for (size_t line = first; line <= last; ++line)
    {
        widest = std::max(widest, columnsOf(rope.text(rope.lineStart(line), lineContentEnd(line)), tabs));
    }
}

void Buffer::apply(std::vector<Edit> edits, EditKind kind)
{
    // Overlapping ranges (two cursors deleting the same word) become one.
    std::vector<Edit> merged;
    for (Edit& edit : edits)
    {
        if (!merged.empty() && edit.start < merged.back().end)
        {
            merged.back().end = std::max(merged.back().end, edit.end);
            merged.back().primary = merged.back().primary || edit.primary;
            continue;
        }
        merged.push_back(std::move(edit));
    }
    bool changes = std::any_of(merged.begin(), merged.end(),
                               [](const Edit& e) { return e.start != e.end || !e.text.empty(); });
    if (!changes)
    {
        return; // Backspace at the start of the file, say
    }

    CursorState before{cursorList, primary};
    std::vector<Change> applied;
    std::vector<Cursor> after;
    size_t newPrimary = 0;
    // Edits go in ascending order; `shift` is how far the earlier ones moved
    // the text after them.
    int64_t shift = 0;
    for (const Edit& edit : merged)
    {
        size_t start = static_cast<size_t>(static_cast<int64_t>(edit.start) + shift);
        size_t length = edit.end - edit.start;
        std::string removed = rope.text(start, start + length);
        rope = rope.replaced(start, start + length, edit.text);
        growWidest(start, start + edit.text.size());
        size_t caret = start + edit.text.size();
        if (edit.primary)
        {
            newPrimary = after.size();
        }
        after.push_back(Cursor{caret, caret, std::nullopt});
        applied.push_back(Change{start, std::move(removed), edit.text});
        shift += static_cast<int64_t>(edit.text.size()) - static_cast<int64_t>(length);
    }
    cursorList = std::move(after);
    primary = newPrimary;
    normalize();

    // Undo: join the open typing group, or start a new one.
    auto now = clock();
    history.resize(historyPosition); // a new edit ends any redo
    bool join = groupOpen && kind != EditKind::Other && !history.empty() && history.back().kind == kind &&
                now - history.back().lastEdit < typingPause;
    uint64_t newState = nextState++;
    if (join)
    {
        Group& group = history.back();
        group.changes.insert(group.changes.end(), std::make_move_iterator(applied.begin()),
                             std::make_move_iterator(applied.end()));
        group.after = {cursorList, primary};
        group.stateAfter = newState;
        group.lastEdit = now;
    }
    else
    {
        history.push_back(Group{std::move(applied), std::move(before), {cursorList, primary}, state, newState, kind, now});
    }
    historyPosition = history.size();
    state = newState;
    groupOpen = kind != EditKind::Other;
}

void Buffer::insert(std::string_view text, EditKind kind, bool spread)
{
    std::string normalized = normalizeLineBreaks(text);
    // One line per cursor: split it out among them.
    std::vector<std::string> pieces;
    if (spread && cursorList.size() > 1)
    {
        std::string_view lineBreak = lineEndingText(ending);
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
        if (pieces.size() != cursorList.size())
        {
            pieces.clear();
        }
    }
    std::vector<Edit> edits;
    for (size_t i = 0; i < cursorList.size(); ++i)
    {
        const Cursor& c = cursorList[i];
        edits.push_back(Edit{c.start(), c.end(), pieces.empty() ? normalized : pieces[i], i == primary});
    }
    apply(std::move(edits), kind);
}

void Buffer::type(std::string_view text)
{
    insert(text, EditKind::Typing, false);
}

void Buffer::paste(std::string_view text)
{
    endGroup();
    insert(text, EditKind::Other, true);
}

void Buffer::newline()
{
    endGroup();
    std::vector<Edit> edits;
    for (size_t i = 0; i < cursorList.size(); ++i)
    {
        const Cursor& c = cursorList[i];
        size_t line = rope.lineOf(c.start());
        // The new line starts with this line's indentation (only as much of
        // it as lies before the cursor).
        size_t indentEnd = std::min(lineIndentEnd(line), c.start());
        std::string text(lineEndingText(ending));
        text += rope.text(rope.lineStart(line), indentEnd);
        edits.push_back(Edit{c.start(), c.end(), std::move(text), i == primary});
    }
    apply(std::move(edits), EditKind::Other);
    endGroup();
}

void Buffer::insertTab()
{
    std::vector<Edit> edits;
    for (size_t i = 0; i < cursorList.size(); ++i)
    {
        const Cursor& c = cursorList[i];
        size_t column = columnOf(c.start());
        edits.push_back(Edit{c.start(), c.end(), std::string(tabs - column % tabs, ' '), i == primary});
    }
    apply(std::move(edits), EditKind::Typing);
}

void Buffer::deleteRanges(const std::function<TextRange(const Cursor&)>& range)
{
    std::vector<Edit> edits;
    for (size_t i = 0; i < cursorList.size(); ++i)
    {
        const Cursor& c = cursorList[i];
        TextRange r = c.hasSelection() ? TextRange{c.start(), c.end()} : range(c);
        edits.push_back(Edit{r.start, r.end, {}, i == primary});
    }
    std::sort(edits.begin(), edits.end(), [](const Edit& a, const Edit& b) { return a.start < b.start; });
    apply(std::move(edits), EditKind::Deleting);
}

void Buffer::deleteBackward()
{
    deleteRanges([&](const Cursor& c) { return TextRange{previousBoundary(c.head), c.head}; });
}

void Buffer::deleteForward()
{
    deleteRanges([&](const Cursor& c) { return TextRange{c.head, nextBoundary(c.head)}; });
}

void Buffer::deleteWordBackward()
{
    deleteRanges([&](const Cursor& c) { return TextRange{wordLeft(c.head), c.head}; });
}

void Buffer::deleteWordForward()
{
    deleteRanges([&](const Cursor& c) { return TextRange{c.head, wordRight(c.head)}; });
}

void Buffer::deleteSelections()
{
    endGroup();
    deleteRanges([](const Cursor& c) { return TextRange{c.head, c.head}; });
    endGroup();
}

std::string Buffer::selectedText() const
{
    std::string out;
    bool first = true;
    for (const Cursor& c : cursorList)
    {
        if (!c.hasSelection())
        {
            continue;
        }
        if (!first)
        {
            out += lineEndingText(ending);
        }
        rope.appendText(c.start(), c.end(), out);
        first = false;
    }
    return out;
}

// --- Undo ---------------------------------------------------------------------

bool Buffer::undo()
{
    if (historyPosition == 0)
    {
        return false;
    }
    endGroup();
    const Group& group = history[--historyPosition];
    // Reversed, last change first: each one's offset is then valid again.
    for (auto change = group.changes.rbegin(); change != group.changes.rend(); ++change)
    {
        rope = rope.replaced(change->offset, change->offset + change->inserted.size(), change->removed);
        growWidest(change->offset, change->offset + change->removed.size());
    }
    cursorList = group.before.cursors;
    primary = group.before.primary;
    state = group.stateBefore;
    return true;
}

bool Buffer::redo()
{
    if (historyPosition == history.size())
    {
        return false;
    }
    endGroup();
    const Group& group = history[historyPosition++];
    for (const Change& change : group.changes)
    {
        rope = rope.replaced(change.offset, change.offset + change.removed.size(), change.inserted);
        growWidest(change.offset, change.offset + change.inserted.size());
    }
    cursorList = group.after.cursors;
    primary = group.after.primary;
    state = group.stateAfter;
    return true;
}

// --- Saving -------------------------------------------------------------------

Buffer::SaveSnapshot Buffer::snapshotForSave(const std::filesystem::path& path)
{
    endGroup();
    return SaveSnapshot{rope, path, state};
}

void Buffer::markSaved(const SaveSnapshot& snapshot)
{
    savedState = snapshot.state;
    filePath = snapshot.path;
}

} // namespace osmium::editor
