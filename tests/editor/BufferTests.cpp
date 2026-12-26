// Editing and undo in one tab: a Buffer with a single TextState.
// TextStateTests.cpp has several.

#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "TextHelpers.h"

#include "editor/TextRanges.h"

#include <algorithm>
#include <chrono>
#include <random>
#include <string>
#include <vector>

using namespace std::literals;
using namespace osmium::editor;
using namespace osmium::editor::testing;

TEST_CASE("buffer: typing inserts at the caret and moves it")
{
    Buffer buffer = makeBuffer("hello");
    TextState state(buffer);
    state.setCursor(5, false);
    state.type(" world");
    CHECK(textOf(buffer) == "hello world");
    CHECK(head(state) == 11);
    CHECK(buffer.modified());
}

TEST_CASE("buffer: left and right step over whole characters")
{
    // a, é (2 bytes), 😀 (4), an invalid byte, CRLF, b
    Buffer buffer = makeBuffer("a\xc3\xa9\xf0\x9f\x98\x80\xff\r\nb");
    TextState state(buffer);
    std::vector<size_t> stops = {0};
    for (int i = 0; i < 7; ++i)
    {
        state.moveRight(false);
        stops.push_back(head(state));
    }
    CHECK(stops == std::vector<size_t>{0, 1, 3, 7, 8, 10, 11, 11});
    std::vector<size_t> back;
    for (int i = 0; i < 7; ++i)
    {
        state.moveLeft(false);
        back.push_back(head(state));
    }
    CHECK(back == std::vector<size_t>{10, 8, 7, 3, 1, 0, 0});
}

TEST_CASE("buffer: word jumps")
{
    Buffer buffer = makeBuffer("int  value = x->y;\nnext");
    TextState state(buffer);
    std::vector<size_t> stops;
    for (int i = 0; i < 9; ++i)
    {
        state.moveWordRight(false);
        stops.push_back(head(state));
    }
    // int | value | = | x | -> | y | ; | (line end, onto next line) | next
    CHECK(stops == std::vector<size_t>{3, 10, 12, 14, 16, 17, 18, 19, 23});
    state.moveWordLeft(false); // to the start of "next"
    CHECK(head(state) == 19);
    state.moveWordLeft(false); // back over the line break
    CHECK(head(state) == 18);
    state.moveWordLeft(false);
    CHECK(head(state) == 17);
}

TEST_CASE("buffer: up and down keep the goal column")
{
    Buffer buffer = makeBuffer("long line here\nab\n\tx\nlong line again");
    TextState state(buffer);
    state.setCursor(10, false); // column 10 of line 0
    state.moveLines(1, false);  // "ab" is shorter: to its end
    CHECK(head(state) == 17);
    state.moveLines(1, false); // "\tx": column 10 is past its end
    CHECK(head(state) == 20);
    state.moveLines(1, false); // back at column 10
    CHECK(buffer.columnOf(head(state)) == 10);
    state.moveLines(1, false); // past the last line: to the end
    CHECK(head(state) == buffer.text().size());
    state.moveLines(-100, false);
    CHECK(head(state) == 0);
}

TEST_CASE("buffer: Home goes to the indentation, then the line start")
{
    Buffer buffer = makeBuffer("    code();");
    TextState state(buffer);
    state.setCursor(9, false);
    state.moveLineStart(false);
    CHECK(head(state) == 4);
    state.moveLineStart(false);
    CHECK(head(state) == 0);
    state.moveLineStart(false);
    CHECK(head(state) == 4);
    state.moveLineEnd(false);
    CHECK(head(state) == 11);
}

TEST_CASE("buffer: CRLF files: line ends, Enter, and pasted line breaks")
{
    Buffer buffer = makeBuffer("    one\r\ntwo", nullptr, LineEnding::Crlf);
    TextState state(buffer);
    CHECK(buffer.lineContentEnd(0) == 7);
    state.setCursor(7, false);
    state.newline(); // the break, then the indentation
    CHECK(textOf(buffer) == "    one\r\n    \r\ntwo");
    state.paste("a\nb\r\nc");
    CHECK(textOf(buffer) == "    one\r\n    a\r\nb\r\nc\r\ntwo");
}

TEST_CASE("buffer: a selection is replaced by typing and removed by Backspace")
{
    Buffer buffer = makeBuffer("hello world");
    TextState state(buffer);
    state.setCursor(0, false);
    state.moveWordRight(true); // select "hello"
    CHECK(state.selectedText() == "hello");
    state.type("bye");
    CHECK(textOf(buffer) == "bye world");
    state.setCursor(3, false);
    state.moveToEnd(true);
    state.deleteBackward();
    CHECK(textOf(buffer) == "bye");
}

TEST_CASE("buffer: several cursors type, delete and paste together")
{
    Buffer buffer = makeBuffer("a1\nb2\nc3");
    TextState state(buffer);
    state.setCursor(1, false);
    state.addCursorBelow();
    state.addCursorBelow();
    REQUIRE(state.cursors().size() == 3);
    state.type("_");
    CHECK(textOf(buffer) == "a_1\nb_2\nc_3");
    state.deleteBackward();
    CHECK(textOf(buffer) == "a1\nb2\nc3");
    // One line per cursor: each gets its own.
    state.paste("X\nY\nZ\n");
    CHECK(textOf(buffer) == "aX1\nbY2\ncZ3");
    // Otherwise each gets the whole text.
    state.paste("--");
    CHECK(textOf(buffer) == "aX--1\nbY--2\ncZ--3");
    checkCursors(state);
    state.keepPrimaryCursor();
    CHECK(state.cursors().size() == 1);
}

TEST_CASE("buffer: cursors added across a shorter line keep the column")
{
    // Lines start at 0, 9 and 11.
    Buffer buffer = makeBuffer("abcdefgh\nx\nabcdefgh");
    TextState state(buffer);
    auto heads = [&] {
        std::vector<size_t> out;
        for (const Cursor& cursor : state.cursors())
        {
            out.push_back(cursor.head);
        }
        return out;
    };
    std::vector<size_t> expected = {5, 10, 16}; // column 5, the end of "x", column 5
    state.setCursor(5, false);
    state.addCursorBelow();
    state.addCursorBelow();
    CHECK(heads() == expected);
    state.setCursor(16, false);
    state.addCursorAbove();
    state.addCursorAbove();
    CHECK(heads() == expected);
}

TEST_CASE("buffer: cursors that meet become one")
{
    Buffer buffer = makeBuffer("abcdef");
    TextState state(buffer);
    state.setCursor(2, false);
    state.addCursor(3);
    state.moveLeft(false); // 1 and 2
    state.moveLeft(false); // 0 and 1
    state.moveLeft(false); // both at 0
    CHECK(state.cursors().size() == 1);
    state.addCursor(4);
    state.moveToEnd(false);
    CHECK(state.cursors().size() == 1);
}

TEST_CASE("buffer: two cursors deleting overlapping words")
{
    Buffer buffer = makeBuffer("one twothree four");
    TextState state(buffer);
    state.setCursor(7, false); // after "two"
    state.addCursor(12);       // after "three"
    state.deleteWordBackward();
    CHECK(textOf(buffer) == "one  four");
    checkCursors(state);
}

TEST_CASE("buffer: typing is undone a run at a time")
{
    FakeClock clock;
    Buffer buffer = makeBuffer("", &clock);
    TextState state(buffer);
    for (char c : "abc"sv)
    {
        state.type(std::string(1, c));
        clock.advance(100ms);
    }
    clock.advance(2s); // a pause: a new group
    state.type("d");
    state.type("e");
    CHECK(buffer.undoGroupCount() == 2);
    state.undo();
    CHECK(textOf(buffer) == "abc");
    state.undo();
    CHECK(textOf(buffer) == "");
    CHECK(!buffer.modified());
    state.redo();
    state.redo();
    CHECK(textOf(buffer) == "abcde");
    CHECK(head(state) == 5);
}

TEST_CASE("buffer: moving, deleting or pasting starts a new undo group")
{
    FakeClock clock;
    Buffer buffer = makeBuffer("", &clock);
    TextState state(buffer);
    state.type("ab");
    state.moveLeft(false);
    state.type("X"); // after a move: new group
    state.deleteBackward();
    state.deleteBackward(); // deleting: one group of its own
    state.type("Y");        // back to typing: new group
    state.paste("P");       // its own group
    state.type("Z");        // new group again
    CHECK(textOf(buffer) == "YPZb");
    CHECK(buffer.undoGroupCount() == 6);
    state.undo();
    CHECK(textOf(buffer) == "YPb");
    state.undo();
    CHECK(textOf(buffer) == "Yb");
    state.undo();
    CHECK(textOf(buffer) == "b");
    state.undo();
    CHECK(textOf(buffer) == "aXb");
    CHECK(head(state) == 2); // the cursors come back too
    state.undo();
    CHECK(textOf(buffer) == "ab");
    CHECK(head(state) == 1);
}

TEST_CASE("buffer: a new edit after undo drops the redo")
{
    Buffer buffer = makeBuffer("");
    TextState state(buffer);
    state.type("a");
    state.newline();
    state.undo();
    CHECK(buffer.canRedo());
    state.type("b");
    CHECK(!buffer.canRedo());
}

TEST_CASE("buffer: saved state survives undo and redo")
{
    FakeClock clock;
    Buffer buffer = makeBuffer("x", &clock);
    TextState state(buffer);
    CHECK(!buffer.modified());
    state.moveToEnd(false);
    state.type("a");
    Buffer::SaveSnapshot snapshot = buffer.snapshotForSave("/tmp/osmium-saved.txt");
    CHECK(snapshot.text.text() == "xa");
    state.type("b"); // straight after a save: not joined to the saved group
    buffer.markSaved(snapshot);
    CHECK(buffer.modified()); // "b" came after the snapshot
    CHECK(buffer.path() == "/tmp/osmium-saved.txt");
    state.undo();
    CHECK(textOf(buffer) == "xa");
    CHECK(!buffer.modified());
    state.undo();
    CHECK(buffer.modified());
    state.redo();
    CHECK(!buffer.modified());
}

TEST_CASE("buffer: copying several selections, and word and line ranges")
{
    Buffer buffer = makeBuffer("alpha beta\ngamma");
    TextState state(buffer);
    state.setSelection(0, 5);
    CHECK(state.selectedText() == "alpha");
    CHECK(buffer.wordRangeAt(7).start == 6);
    CHECK(buffer.wordRangeAt(7).end == 10);
    CHECK(buffer.wordRangeAt(10).start == 6); // at the line's end: the word before
    CHECK(buffer.lineRangeAt(3).end == 11);  // with its line break
    state.setSelection(6, 10);
    state.addCursor(11);
    state.moveLineEnd(true);
    CHECK(state.selectedText() == "beta\ngamma");
}

TEST_CASE("buffer: clicks land on the nearest character boundary")
{
    Buffer buffer = makeBuffer("\tab");
    CHECK(buffer.offsetAtColumn(0, 1.9) == 0); // the first half of the tab
    CHECK(buffer.offsetAtColumn(0, 2.1) == 1); // the second half
    CHECK(buffer.offsetAtColumn(0, 4.4) == 1);
    CHECK(buffer.offsetAtColumn(0, 4.6) == 2);
    CHECK(buffer.offsetAtColumn(0, 99.0) == 3);
}

TEST_CASE("buffer: editing grows the widest line")
{
    Buffer buffer = makeBuffer("ab");
    TextState state(buffer);
    state.moveToEnd(false);
    state.type("cdef");
    CHECK(buffer.widestLine() == 6);
    state.paste("\n\t\tx"); // a tab-expanded line
    CHECK(buffer.widestLine() == 9);
}

// Random commands against a plain-string model: every edit must match it,
// the cursors must stay valid, and undoing and redoing everything must
// pass back through exactly the same texts.
TEST_CASE("buffer: random editing with several cursors, then undo and redo all of it")
{
    std::mt19937 random(7);
    FakeClock clock;
    std::string start = "int main()\r\n{\n    return 0; // caf\xc3\xa9 \xe2\x86\x92 \xf0\x9f\x98\x80\n}\n\t\xff end";
    Buffer buffer = makeBuffer(start, &clock);
    TextState state(buffer);
    const char* typed[] = {"x", "yz", "\xc3\xa9", "\xf0\x9f\x98\x80", "\t", " ", "{}", "line\nbreak", "\r\n"};

    std::vector<std::string> texts = {textOf(buffer)}; // after each undo group
    for (int step = 0; step < 3000; ++step)
    {
        clock.advance(2s); // every edit its own group, so each can be checked
        size_t groupsBefore = buffer.undoGroupCount();
        std::vector<Cursor> before(state.cursors().begin(), state.cursors().end());
        std::string model = textOf(buffer);
        int kind = std::uniform_int_distribution<int>(0, 13)(random);
        switch (kind)
        {
        case 0: state.moveLeft(random() % 2); break;
        case 1: state.moveRight(random() % 2); break;
        case 2: state.moveWordLeft(random() % 2); break;
        case 3: state.moveWordRight(random() % 2); break;
        case 4: state.moveLines(static_cast<long>(random() % 5) - 2, random() % 2); break;
        case 5:
            state.setCursor(buffer.offsetAtColumn(random() % buffer.text().lineCount(), random() % 30), false);
            break;
        case 6:
            if (state.cursors().size() < 6)
            {
                state.addCursor(buffer.offsetAtColumn(random() % buffer.text().lineCount(), random() % 30));
            }
            break;
        case 7: state.keepPrimaryCursor(); break;
        case 8:
        case 9:
        {
            // Typing: the model replaces each selection, last first.
            std::string text = typed[random() % std::size(typed)];
            std::string normalized;
            for (size_t i = 0; i < text.size(); ++i)
            {
                if (text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n')
                {
                    continue;
                }
                normalized += text[i];
            }
            state.type(text);
            for (auto c = before.rbegin(); c != before.rend(); ++c)
            {
                model.replace(c->start(), c->end() - c->start(), normalized);
            }
            CHECK(textOf(buffer) == model);
            break;
        }
        case 10:
        case 11:
        {
            bool backward = kind == 10;
            // The model deletes each selection, or one character beside it.
            std::vector<std::pair<size_t, size_t>> ranges;
            for (const Cursor& c : before)
            {
                if (c.hasSelection())
                {
                    ranges.emplace_back(c.start(), c.end());
                }
                else if (backward)
                {
                    ranges.emplace_back(buffer.previousBoundary(c.head), c.head);
                }
                else
                {
                    ranges.emplace_back(c.head, buffer.nextBoundary(c.head));
                }
            }
            backward ? state.deleteBackward() : state.deleteForward();
            for (auto r = ranges.rbegin(); r != ranges.rend(); ++r)
            {
                model.erase(r->first, r->second - r->first);
            }
            CHECK(textOf(buffer) == model);
            break;
        }
        case 12: state.newline(); break;
        case 13: state.paste(state.selectedText().empty() ? "paste" : state.selectedText()); break;
        }
        checkCursors(state);
        REQUIRE(buffer.text().checkInvariants() == "");
        if (buffer.undoGroupCount() > groupsBefore)
        {
            texts.push_back(textOf(buffer));
        }
    }
    REQUIRE(buffer.undoGroupCount() == texts.size() - 1);
    for (size_t i = texts.size() - 1; i > 0; --i)
    {
        REQUIRE(state.undo());
        REQUIRE(textOf(buffer) == texts[i - 1]);
        checkCursors(state);
    }
    CHECK(!state.undo());
    CHECK(textOf(buffer) == start);
    CHECK(!buffer.modified());
    for (size_t i = 1; i < texts.size(); ++i)
    {
        REQUIRE(state.redo());
        REQUIRE(textOf(buffer) == texts[i]);
    }
    CHECK(!state.redo());
}

TEST_CASE("buffer: another tab width")
{
    Buffer buffer = makeBuffer("\tab\n\t\tx\r\nlong enough");
    TextState state(buffer);
    buffer.setTabWidth(8);
    CHECK(buffer.tabWidth() == 8);
    CHECK(buffer.columnOf(1) == 8);
    CHECK(buffer.widestLine() == 17); // two tabs and the x
    buffer.setTabWidth(2);
    CHECK(buffer.columnOf(1) == 2);
    CHECK(buffer.widestLine() == 11); // shrinks too
    CHECK(!buffer.modified());
    state.setCursor(0, false);
    state.insertTab();
    CHECK(textOf(buffer).starts_with("  \t"));
}

TEST_CASE("buffer: trying something out")
{
    Buffer buffer(Document{.path = {}, .text = osmium::buffer::Rope("one two one"), .stamp = {}, .realPath = {}});
    TextState state(buffer);
    TextState other(buffer);
    TextRanges ranges(buffer);
    state.setCursor(11, false);
    state.type("!");
    buffer.markSaved(buffer.snapshotForSave("a"));
    uint64_t version = buffer.version();
    other.setCursor(9, false);
    ranges.set({{4, 7}});
    buffer.tryOut(state, {{0, 3, "three"}, {8, 11, "three"}});
    CHECK(buffer.text().text() == "three two three!");
    CHECK(buffer.isTrying());
    CHECK(buffer.version() != version);
    CHECK_FALSE(buffer.modified());
    CHECK(ranges.all()[0] == TextRange{6, 9});
    buffer.tryOut(state, {{0, 5, ""}, {10, 15, ""}});
    CHECK(buffer.text().text() == " two !");
    buffer.endTrying();
    buffer.endTrying(); // does no harm
    CHECK(buffer.text().text() == "one two one!");
    CHECK(buffer.version() == version);
    CHECK(state.primaryCursor().head == 12);
    CHECK(other.primaryCursor().head == 9);
    CHECK(ranges.all()[0] == TextRange{4, 7});

    // An edit ends it, also undo.
    buffer.tryOut(state, {{0, 3, "x"}});
    state.undo();
    CHECK(buffer.text().text() == "one two one");
    buffer.tryOut(state, {{0, 3, "x"}});
    state.setCursor(0, false);
    state.type("y");
    CHECK(buffer.text().text() == "yone two one");
}

TEST_CASE("text ranges: after an edit")
{
    TextRange range = {5, 8};
    CHECK(rangeAfter(range, 1, 2, 3) == TextRange{6, 9});
    CHECK(rangeAfter(range, 5, 0, 2) == TextRange{7, 10});
    CHECK(rangeAfter(range, 8, 0, 2) == range);
    CHECK(rangeAfter(range, 6, 1, 3) == TextRange{5, 10});
    CHECK(rangeAfter(range, 5, 3, 4) == TextRange{5, 9});
    CHECK(rangeAfter(range, 5, 3, 0) == TextRange{5, 5});
    CHECK(rangeAfter(range, 4, 5, 9) == TextRange{4, 4});
    CHECK(rangeAfter(range, 3, 4, 1) == TextRange{4, 5});
    CHECK(rangeAfter(range, 7, 4, 1) == TextRange{5, 7});
}
