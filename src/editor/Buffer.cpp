#include "editor/Buffer.h"

#include "core/Characters.h"
#include "core/Utf8.h"
#include "editor/TextState.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <ranges>

namespace osmium::editor {

namespace {

// How typing is grouped for undo (spec §7): a pause this long starts a new
// group.
constexpr std::chrono::milliseconds typingPause{1000};

// From this many on, replacements close to each other are made as one.
constexpr size_t manyReplacements = 1000;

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
    return isWordCharacter(c) ? CharClass::Word : CharClass::Punctuation;
}

} // namespace

Buffer::Buffer(Document document, size_t tabWidth, Clock clockFunction)
    : rope(std::move(document.text)), filePath(std::move(document.path)), ending(document.lineEnding),
      fileEncoding(document.encoding), savedEncoding(document.encoding), tabs(tabWidth), widest(document.widestLine),
      ownIndentation(document.indentation), clock(std::move(clockFunction))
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
    for (TextState* textState : textStates)
    {
        for (Cursor& cursor : textState->cursorState.cursors)
        {
            cursor.goalColumn.reset();
        }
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

TextRange Buffer::nameRangeAt(size_t offset) const
{
    offset = std::min(offset, rope.size());
    for (size_t at : {offset, previousBoundary(offset)})
    {
        if (classify(characterAt(at)) == CharClass::Word)
        {
            return wordRangeAt(at);
        }
    }
    return {offset, offset};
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

void Buffer::measure(std::span<const Change> changes, bool undone)
{
    int64_t shift = 0; // how far the changes before moved the text, if they're undone
    size_t next = 0;   // the first line that hasn't been measured yet
    for (const Change& change : changes)
    {
        const std::string& text = undone ? change.removed : change.inserted;
        size_t start = static_cast<size_t>(static_cast<int64_t>(change.offset) - (undone ? shift : 0));
        size_t last = rope.lineOf(start + text.size());
        for (size_t line = std::max(next, rope.lineOf(start)); line <= last; ++line)
        {
            widest = std::max(widest, columnsOf(rope.text(rope.lineStart(line), lineContentEnd(line)), tabs));
        }
        next = std::max(next, last + 1);
        shift += static_cast<int64_t>(change.inserted.size()) - static_cast<int64_t>(change.removed.size());
    }
}

void Buffer::replace(const TextState* by, size_t offset, size_t length, std::string_view text)
{
    std::string removed = rope.text(offset, offset + length);
    rope = rope.replaced(offset, offset + length, text);
    for (TextState* textState : textStates)
    {
        if (textState != by)
        {
            textState->shift(offset, removed, text, by == nullptr);
        }
        textState->shiftClosers(offset, length, text.size());
    }
    for (TextWatcher* watcher : watchers)
    {
        watcher->replaced(offset, length, text.size());
    }
}

void Buffer::settleCursors()
{
    for (TextState* textState : textStates)
    {
        for (Cursor& cursor : textState->cursorState.cursors)
        {
            cursor.head = snapToBoundary(cursor.head);
            cursor.anchor = snapToBoundary(cursor.anchor);
        }
        textState->normalize();
    }
}

size_t Buffer::snapToBoundary(size_t offset) const
{
    offset = std::min(offset, rope.size());
    size_t from = offset >= 3 ? offset - 3 : 0;
    std::string window = rope.text(from, std::min(rope.size(), offset + 3));
    size_t at = offset - from; // where `offset` is in the window
    if (at > 0 && window[at - 1] == '\r' && window.substr(at).starts_with('\n'))
    {
        return offset - 1;
    }
    // Back to the byte that starts a sequence: does the sequence go on past
    // the offset?
    for (size_t back = 1; back <= at; ++back)
    {
        if ((static_cast<uint8_t>(window[at - back]) & 0xC0) != 0x80)
        {
            size_t end = at - back;
            decodeUtf8(window, end);
            return end > at ? offset - back : offset;
        }
    }
    return offset;
}

void Buffer::apply(TextState& by, std::vector<Edit> edits, EditKind kind)
{
    endTrying();
    // Overlapping ranges (two cursors deleting the same word) become one.
    std::vector<Edit> merged;
    for (Edit& edit : edits)
    {
        if (!merged.empty() && edit.start < merged.back().end)
        {
            merged.back().end = std::max(merged.back().end, edit.end);
            merged.back().primary = merged.back().primary || edit.primary;
            merged.back().cursor.reset();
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

    CursorState before = by.cursorState;
    std::vector<Change> applied;
    CursorState after{{}, 0};
    // Edits go in ascending order; `shift` is how far the earlier ones moved
    // the text after them.
    int64_t shift = 0;
    for (const Edit& edit : merged)
    {
        size_t start = static_cast<size_t>(static_cast<int64_t>(edit.start) + shift);
        size_t length = edit.end - edit.start;
        std::string removed = rope.text(start, start + length);
        replace(&by, start, length, edit.text);
        Cursor inText = edit.cursor.value_or(Cursor{edit.text.size(), edit.text.size(), std::nullopt});
        if (edit.primary)
        {
            after.primary = after.cursors.size();
        }
        after.cursors.push_back(Cursor{start + inText.head, start + inText.anchor, std::nullopt});
        applied.push_back(Change{start, std::move(removed), edit.text});
        shift += static_cast<int64_t>(edit.text.size()) - static_cast<int64_t>(length);
    }
    measure(applied, false);
    by.cursorState = std::move(after);
    settleCursors();

    // Undo: join the open typing group, or start a new one.
    auto now = clock();
    history.resize(historyPosition); // a new edit ends any redo
    bool join = groupOwner == &by && kind != EditKind::Other && !history.empty() && history.back().kind == kind &&
                now - history.back().lastEdit < typingPause;
    uint64_t newState = nextState++;
    if (join)
    {
        Group& group = history.back();
        group.changes.insert(group.changes.end(), std::make_move_iterator(applied.begin()),
                             std::make_move_iterator(applied.end()));
        group.after = by.cursorState;
        group.stateAfter = newState;
        group.lastEdit = now;
    }
    else
    {
        history.push_back(Group{std::move(applied), std::move(before), by.cursorState, state, newState, kind, now});
    }
    historyPosition = history.size();
    state = newState;
    groupOwner = kind != EditKind::Other ? &by : nullptr;
}

std::vector<Buffer::Change> Buffer::replaceEach(std::vector<Replacement> replacements, const TextState* by)
{
    std::vector<Change> applied;
    applied.reserve(replacements.size());
    int64_t shift = 0; // as in apply()
    for (Replacement& each : replacements)
    {
        size_t start = static_cast<size_t>(static_cast<int64_t>(each.start) + shift);
        size_t length = each.end - each.start;
        std::string removed = rope.text(start, start + length);
        replace(by, start, length, each.text);
        shift += static_cast<int64_t>(each.text.size()) - static_cast<int64_t>(length);
        applied.push_back(Change{start, std::move(removed), std::move(each.text)});
    }
    measure(applied, false);
    return applied;
}

void Buffer::addGroup(Group group)
{
    history.resize(historyPosition); // a new edit ends any redo
    group.stateBefore = state;
    group.stateAfter = nextState++;
    group.kind = EditKind::Other;
    group.lastEdit = clock();
    state = group.stateAfter;
    history.push_back(std::move(group));
    historyPosition = history.size();
    groupOwner = nullptr;
}

void Buffer::finishPaste(const TextState& by, bool joins)
{
    if (historyPosition != history.size() || history.empty())
    {
        return;
    }
    history.back().after = by.cursorState;
    if (joins && history.size() > 1)
    {
        Group& last = history.back();
        Group& group = history[history.size() - 2];
        group.changes.insert(group.changes.end(), std::make_move_iterator(last.changes.begin()),
                             std::make_move_iterator(last.changes.end()));
        group.after = std::move(last.after);
        group.stateAfter = last.stateAfter;
        group.kind = EditKind::Other;
        history.pop_back();
        historyPosition = history.size();
    }
}

void Buffer::replaceAll(TextState& by, std::span<const TextRange> ranges,
                        const std::function<std::string(size_t index)>& textFor)
{
    if (ranges.empty())
    {
        return;
    }
    endTrying();
    // Each replacement takes some time, however short it is. So if there are
    // many, those close together become one, with what's between them.
    size_t closest = ranges.size() > manyReplacements ? 1024 : 0;
    std::vector<Replacement> replacements;
    for (size_t i = 0; i < ranges.size(); ++i)
    {
        const TextRange& range = ranges[i];
        if (!replacements.empty() && range.start - replacements.back().end < closest)
        {
            Replacement& last = replacements.back();
            rope.appendText(last.end, range.start, last.text);
            last.text += textFor(i);
            last.end = range.end;
            continue;
        }
        replacements.push_back({range.start, range.end, textFor(i)});
    }
    CursorState before = by.cursorState;
    std::vector<Change> applied = replaceEach(std::move(replacements));
    settleCursors();
    addGroup({.changes = std::move(applied), .before = std::move(before), .after = by.cursorState});
}

// --- Undo ---------------------------------------------------------------------

// Whether each change is after the ones before it. Typing that was joined to
// one group isn't, if there are several cursors: but then it's not much.
bool Buffer::isAscending(std::span<const Change> changes)
{
    return std::ranges::adjacent_find(changes, [](const Change& a, const Change& b) {
               return b.offset < a.offset + a.inserted.size();
           }) == changes.end();
}

bool Buffer::undo(TextState& by)
{
    endTrying();
    if (historyPosition == 0)
    {
        return false;
    }
    groupOwner = nullptr;
    const Group& group = history[--historyPosition];
    bool inOrder = isAscending(group.changes);
    // Reversed, last change first: each one's offset is then valid again.
    for (auto change = group.changes.rbegin(); change != group.changes.rend(); ++change)
    {
        replace(group.before ? &by : nullptr, change->offset, change->inserted.size(), change->removed);
        if (!inOrder)
        {
            measure({&*change, 1}, true);
        }
    }
    if (inOrder)
    {
        measure(group.changes, true);
    }
    if (group.before)
    {
        by.cursorState = *group.before;
    }
    else
    {
        findLineEnding();
    }
    settleCursors();
    state = group.stateBefore;
    return true;
}

bool Buffer::redo(TextState& by)
{
    endTrying();
    if (historyPosition == history.size())
    {
        return false;
    }
    groupOwner = nullptr;
    const Group& group = history[historyPosition++];
    bool inOrder = isAscending(group.changes);
    for (const Change& change : group.changes)
    {
        replace(group.after ? &by : nullptr, change.offset, change.removed.size(), change.inserted);
        if (!inOrder)
        {
            measure({&change, 1}, false);
        }
    }
    if (inOrder)
    {
        measure(group.changes, false);
    }
    if (group.after)
    {
        by.cursorState = *group.after;
    }
    else
    {
        findLineEnding();
    }
    settleCursors();
    state = group.stateAfter;
    return true;
}

// --- Trying something out ---------------------------------------------------------

void Buffer::tryOut(TextState& by, std::vector<Replacement> replacements)
{
    if (!trial)
    {
        trial.emplace();
        trial->text = rope;
        trial->state = state;
        for (TextState* textState : textStates)
        {
            trial->cursors.emplace_back(textState, textState->cursorState);
        }
    }
    std::ranges::move(replaceEach(std::move(replacements), &by), std::back_inserter(trial->changes));
    settleCursors();
    groupOwner = nullptr;
    state = nextState++;
}

void Buffer::endTrying()
{
    if (!trial)
    {
        return;
    }
    Trial ended = std::move(*std::exchange(trial, std::nullopt));
    for (const Change& change : ended.changes | std::views::reverse)
    {
        replace(nullptr, change.offset, change.inserted.size(), change.removed);
    }
    for (const auto& [textState, cursors] : ended.cursors)
    {
        if (std::ranges::contains(textStates, textState)) // it may be gone
        {
            textState->cursorState = cursors;
        }
    }
    settleCursors();
    state = ended.state;
}

// --- Changes on disk -------------------------------------------------------------

void Buffer::findLineEnding()
{
    size_t end = rope.lineEnd(0);
    if (end < rope.size()) // with no line break, it stays as it was
    {
        ending = end > 0 && rope.text(end - 1, end) == "\r" ? LineEnding::Crlf : LineEnding::Lf;
    }
}

void Buffer::edit(std::vector<Replacement> replacements)
{
    endTrying();
    std::vector<Change> applied = replaceEach(std::move(replacements));
    findLineEnding();
    settleCursors();
    addGroup({.changes = std::move(applied)});
}

void Buffer::reload(std::vector<Replacement> replacements, buffer::Encoding encoding)
{
    endTrying();
    if (!replacements.empty()) // else only the encoding is another one
    {
        edit(std::move(replacements));
    }
    fileEncoding = encoding;
    savedEncoding = encoding;
    savedState = state;
    diskMatches = true;
}

// --- Saving -------------------------------------------------------------------

Buffer::SaveSnapshot Buffer::snapshotForSave(const std::filesystem::path& path)
{
    endTrying();
    groupOwner = nullptr;
    return SaveSnapshot{rope, path, state, fileEncoding};
}

void Buffer::markSaved(const SaveSnapshot& snapshot)
{
    savedState = snapshot.state;
    savedEncoding = snapshot.encoding;
    diskMatches = true;
    filePath = snapshot.path;
}

} // namespace osmium::editor
