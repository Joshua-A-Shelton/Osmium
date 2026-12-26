#pragma once

// One tab's place in a file (spec §10.5): its cursors and selections, and
// how far it's scrolled. Several can share a Buffer, one for each tab that
// shows the file, and each edits the same text with cursors of its own.
//
// An edit made through one shifts the others' cursors, so that they stay on
// the same text; one inside text that's removed goes to where it was.

#include "editor/Buffer.h"

#include <cstddef>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace osmium::editor {

// Where a view is scrolled to: the line at the top and the column at the
// left edge, both fractional. In lines and columns rather than pixels, so
// another font size or display scale keeps the same text at the top. double,
// as is all arithmetic on positions in the document: a float's 7 digits run
// out about a million lines down.
struct ScrollPosition
{
    double line = 0;
    double column = 0;
};

// A place in lines and columns, which needn't have any text.
struct LineColumn
{
    size_t line = 0;
    size_t column = 0;
    bool operator==(const LineColumn&) const = default;
};

// Whether a move of the cursor is one that the user may want to go back from.
enum class Jump
{
    No,
    IfFar, // if it's by more than a few lines
    Yes,
};

class TextState
{
public:
    // One caret at the start. The buffer must outlive it.
    explicit TextState(Buffer& buffer);
    ~TextState();
    TextState(const TextState& other); // another on the same buffer, at the same place
    TextState& operator=(const TextState&) = delete;

    const Buffer& buffer() const
    {
        return target;
    }

    // Kept here, set by the view.
    ScrollPosition scroll;
    // The view is to bring the cursor into sight, once it shows this.
    bool reveal = false;
    // And to show the message of the problem that's there.
    bool tellProblem = false;
    // What the latest move was; PlaceHistory takes note, and resets it.
    Jump jump = Jump::No;

    // --- Cursors ---
    // Sorted by position, never overlapping, and at least one.
    std::span<const Cursor> cursors() const
    {
        return cursorState.cursors;
    }
    // The cursor the view keeps in sight: the one most recently placed.
    const Cursor& primaryCursor() const
    {
        return cursorState.cursors[cursorState.primary];
    }

    // Moves every cursor. With `extend` (Shift), each selection's anchor
    // stays and the selection grows or shrinks; without, selections end.
    void moveLeft(bool extend);  // a selection without extend: to its start
    void moveRight(bool extend); // ... to its end
    void moveWordLeft(bool extend);
    void moveWordRight(bool extend);
    void moveLines(long lines, bool extend); // up (negative) or down, keeping the goal column
    void moveLineStart(bool extend); // to the first non-blank, or the line's start if already there
    void moveLineEnd(bool extend);
    void moveToStart(bool extend);
    void moveToEnd(bool extend);
    void selectAll();

    // One cursor at `offset` (a click); with `extend`, the primary
    // cursor's selection reaches to it instead (a Shift+click or a drag).
    void setCursor(size_t offset, bool extend);
    // One cursor selecting [anchor, head) (word or line drags).
    void setSelection(size_t anchor, size_t head);
    // Another cursor, which becomes the primary one (Alt+click).
    void addCursor(size_t offset);
    // A cursor on the line above the first / below the last, at the same
    // column as the primary one (kept across shorter lines, as in moveLines).
    void addCursorAbove();
    void addCursorBelow();
    // Column selection: a cursor on each line from one corner to the other,
    // which selects what's between their columns. Lines that end before them
    // have none. (If all do, there's one at the end of `head`'s line.)
    void selectColumns(LineColumn anchor, LineColumn head);
    // Makes it larger or smaller, moving its head's corner. If there's no
    // column selection, the primary cursor becomes one.
    void growColumns(long lines, long columns);
    // The head's corner; nothing if the cursors aren't a column selection, or
    // were moved or used since.
    std::optional<LineColumn> columnsHead() const;
    // Back to just the primary cursor (Escape).
    void keepPrimaryCursor();

    // --- Editing ---
    // Changes the buffer, for every tab that shows it.
    // Each edit replaces every cursor's selection. Line breaks in `text`
    // become the file's own.
    void type(std::string_view text); // typing: grouped for undo
    // Any edit: for each cursor, what it replaces by which text, and where
    // it is in that text afterwards.
    struct CursorEdit
    {
        size_t start;
        size_t end;
        std::string text;
        std::optional<Cursor> cursor = {}; // else it's at the end
    };
    void editEach(Buffer::EditKind kind, const std::function<CursorEdit(const Cursor&)>& edit);
    // The same, with replacements elsewhere in the text, which are in order and
    // apart: all of it is one step for undo. They're made first, so `edit` sees
    // the text with them.
    void editWithOthers(std::span<const Replacement> others, const std::function<CursorEdit(const Cursor&)>& edit);
    // A group of its own. If there are several cursors and `text` has
    // exactly one line per cursor, each cursor gets its own line (pasting
    // what several cursors copied). Returns where the text is now.
    std::vector<TextRange> paste(std::string_view text);
    void newline();     // a line break, then the current line's indentation
    void insertTab();   // a tab, or spaces to the next stop, as the file has it
    void deleteBackward(); // the selection, else the character before
    void deleteForward();  // the selection, else the character after
    void deleteWordBackward();
    void deleteWordForward();
    void deleteSelections(); // for cut
    // Replaces all of these ranges, which are in order and apart, as the
    // replacer has it. The cursors stay where they are in the text.
    void replaceAll(std::span<const TextRange> ranges, const buffer::Replacer& replacer);
    // The same, each by the text for its index.
    void replaceAll(std::span<const TextRange> ranges, const std::function<std::string(size_t index)>& textFor);
    // Puts the lines of `text` below each other, from the cursor's column on.
    // Spaces fill up what's too short, and lines are added at the text's end.
    // With several cursors, it's as paste(), or if there's one for each line
    // that isn't empty, those lines.
    void pasteColumns(std::string_view text);
    // The selected text, one selection per line, for copying ("" if
    // nothing is selected). Of a column selection, lines without a cursor are
    // there too, as empty ones.
    std::string selectedText() const;

    // --- Closing brackets and quotes that weren't typed ---
    // They were added right after an opening one. Typing one steps over it;
    // until then, they're known by where they are.
    void addCloser(size_t offset);
    bool isAddedCloser(size_t offset) const;
    // Moves every cursor past the one it's at, as a part of the typing.
    void stepOverClosers();

    // --- Undo ---
    // The file's latest change, even if it was made in another tab. The
    // cursors go to it.
    bool undo();
    bool redo();

    // --- Watching ---
    // The watcher must be taken off before this goes.
    void watch(TextWatcher& watcher);
    void unwatch(TextWatcher& watcher);

private:
    friend class Buffer;

    // Moves each cursor's head to `to(cursor)`; with `extend` the anchor
    // stays, else it follows.
    void moveEach(bool extend, const std::function<size_t(const Cursor&)>& to, bool keepGoal = false);
    // Adds a cursor on `line`, at the primary cursor's (goal) column.
    void addCursorOnLine(size_t line);
    // Sorts the cursors and merges any that overlap.
    void normalize();
    // The column selection, if the cursors still are one.
    struct Columns
    {
        LineColumn anchor;
        LineColumn head;
        // The cursors it made, and for which text.
        uint64_t version;
        size_t count;
        Cursor first;
        Cursor last;
    };
    const Columns* currentColumns() const;
    // `spread`: one line of `text` to each cursor, if the counts match.
    void insert(std::string_view text, Buffer::EditKind kind, bool spread);
    void shiftClosers(size_t offset, size_t removed, size_t inserted); // for any edit
    void deleteRanges(const std::function<TextRange(const Cursor&)>& range);
    // Another TextState replaced `removed`, at `offset`, by `inserted`. With
    // `rewritten` another program did: what's there now is probably the same
    // text, changed a little, so a position in it keeps its line and column.
    void shift(size_t offset, std::string_view removed, std::string_view inserted, bool rewritten);

    Buffer& target;
    CursorState cursorState;
    std::optional<Columns> columns;
    std::vector<size_t> closers; // the added ones; the latest last
};

} // namespace osmium::editor
