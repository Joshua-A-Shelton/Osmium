#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "editor/Buffer.h"

#include <algorithm>
#include <chrono>
#include <random>
#include <string>
#include <vector>

using namespace std::literals;
using osmium::editor::Buffer;
using osmium::editor::Cursor;
using osmium::editor::Document;
using osmium::editor::LineEnding;

namespace {

// A clock the test moves by hand, for undo grouping.
struct FakeClock
{
    std::chrono::steady_clock::time_point now{};
    void advance(std::chrono::milliseconds by)
    {
        now += by;
    }
};

Buffer makeBuffer(std::string_view text, FakeClock* clock = nullptr, LineEnding ending = LineEnding::Lf)
{
    Document document;
    document.text = osmium::buffer::Rope(text);
    document.lineEnding = ending;
    document.widestLine = 0;
    Buffer::Clock tick = clock ? Buffer::Clock([clock] { return clock->now; })
                               : Buffer::Clock(std::chrono::steady_clock::now);
    return Buffer(std::move(document), 4, tick);
}

std::string textOf(const Buffer& buffer)
{
    return buffer.text().text();
}

size_t head(const Buffer& buffer)
{
    return buffer.primaryCursor().head;
}

// Every cursor sorted, apart, and on a character boundary.
void checkCursors(const Buffer& buffer)
{
    auto cursors = buffer.cursors();
    REQUIRE(!cursors.empty());
    for (size_t i = 0; i < cursors.size(); ++i)
    {
        for (size_t offset : {cursors[i].head, cursors[i].anchor})
        {
            REQUIRE(offset <= buffer.text().size());
            // On a boundary: stepping forward then back returns here.
            if (offset < buffer.text().size())
            {
                REQUIRE(buffer.previousBoundary(buffer.nextBoundary(offset)) == offset);
            }
        }
        if (i > 0)
        {
            REQUIRE(cursors[i - 1].end() <= cursors[i].start());
            REQUIRE(cursors[i - 1].start() < cursors[i].start());
        }
    }
}

} // namespace

TEST_CASE("buffer: typing inserts at the caret and moves it")
{
    Buffer buffer = makeBuffer("hello");
    buffer.setCursor(5, false);
    buffer.type(" world");
    CHECK(textOf(buffer) == "hello world");
    CHECK(head(buffer) == 11);
    CHECK(buffer.modified());
}

TEST_CASE("buffer: left and right step over whole characters")
{
    // a, é (2 bytes), 😀 (4), an invalid byte, CRLF, b
    Buffer buffer = makeBuffer("a\xc3\xa9\xf0\x9f\x98\x80\xff\r\nb");
    std::vector<size_t> stops = {0};
    for (int i = 0; i < 7; ++i)
    {
        buffer.moveRight(false);
        stops.push_back(head(buffer));
    }
    CHECK(stops == std::vector<size_t>{0, 1, 3, 7, 8, 10, 11, 11});
    std::vector<size_t> back;
    for (int i = 0; i < 7; ++i)
    {
        buffer.moveLeft(false);
        back.push_back(head(buffer));
    }
    CHECK(back == std::vector<size_t>{10, 8, 7, 3, 1, 0, 0});
}

TEST_CASE("buffer: word jumps")
{
    Buffer buffer = makeBuffer("int  value = x->y;\nnext");
    std::vector<size_t> stops;
    for (int i = 0; i < 9; ++i)
    {
        buffer.moveWordRight(false);
        stops.push_back(head(buffer));
    }
    // int | value | = | x | -> | y | ; | (line end, onto next line) | next
    CHECK(stops == std::vector<size_t>{3, 10, 12, 14, 16, 17, 18, 19, 23});
    buffer.moveWordLeft(false); // to the start of "next"
    CHECK(head(buffer) == 19);
    buffer.moveWordLeft(false); // back over the line break
    CHECK(head(buffer) == 18);
    buffer.moveWordLeft(false);
    CHECK(head(buffer) == 17);
}

TEST_CASE("buffer: up and down keep the goal column")
{
    Buffer buffer = makeBuffer("long line here\nab\n\tx\nlong line again");
    buffer.setCursor(10, false); // column 10 of line 0
    buffer.moveLines(1, false);  // "ab" is shorter: to its end
    CHECK(head(buffer) == 17);
    buffer.moveLines(1, false); // "\tx": column 10 is past its end
    CHECK(head(buffer) == 20);
    buffer.moveLines(1, false); // back at column 10
    CHECK(buffer.columnOf(head(buffer)) == 10);
    buffer.moveLines(1, false); // past the last line: to the end
    CHECK(head(buffer) == buffer.text().size());
    buffer.moveLines(-100, false);
    CHECK(head(buffer) == 0);
}

TEST_CASE("buffer: Home goes to the indentation, then the line start")
{
    Buffer buffer = makeBuffer("    code();");
    buffer.setCursor(9, false);
    buffer.moveLineStart(false);
    CHECK(head(buffer) == 4);
    buffer.moveLineStart(false);
    CHECK(head(buffer) == 0);
    buffer.moveLineStart(false);
    CHECK(head(buffer) == 4);
    buffer.moveLineEnd(false);
    CHECK(head(buffer) == 11);
}

TEST_CASE("buffer: CRLF files: line ends, Enter, and pasted line breaks")
{
    Buffer buffer = makeBuffer("    one\r\ntwo", nullptr, LineEnding::Crlf);
    CHECK(buffer.lineContentEnd(0) == 7);
    buffer.setCursor(7, false);
    buffer.newline(); // the break, then the indentation
    CHECK(textOf(buffer) == "    one\r\n    \r\ntwo");
    buffer.paste("a\nb\r\nc");
    CHECK(textOf(buffer) == "    one\r\n    a\r\nb\r\nc\r\ntwo");
}

TEST_CASE("buffer: a selection is replaced by typing and removed by Backspace")
{
    Buffer buffer = makeBuffer("hello world");
    buffer.setCursor(0, false);
    buffer.moveWordRight(true); // select "hello"
    CHECK(buffer.selectedText() == "hello");
    buffer.type("bye");
    CHECK(textOf(buffer) == "bye world");
    buffer.setCursor(3, false);
    buffer.moveToEnd(true);
    buffer.deleteBackward();
    CHECK(textOf(buffer) == "bye");
}

TEST_CASE("buffer: several cursors type, delete and paste together")
{
    Buffer buffer = makeBuffer("a1\nb2\nc3");
    buffer.setCursor(1, false);
    buffer.addCursorBelow();
    buffer.addCursorBelow();
    REQUIRE(buffer.cursors().size() == 3);
    buffer.type("_");
    CHECK(textOf(buffer) == "a_1\nb_2\nc_3");
    buffer.deleteBackward();
    CHECK(textOf(buffer) == "a1\nb2\nc3");
    // One line per cursor: each gets its own.
    buffer.paste("X\nY\nZ\n");
    CHECK(textOf(buffer) == "aX1\nbY2\ncZ3");
    // Otherwise each gets the whole text.
    buffer.paste("--");
    CHECK(textOf(buffer) == "aX--1\nbY--2\ncZ--3");
    checkCursors(buffer);
    buffer.keepPrimaryCursor();
    CHECK(buffer.cursors().size() == 1);
}

TEST_CASE("buffer: cursors added across a shorter line keep the column")
{
    // Lines start at 0, 9 and 11.
    Buffer buffer = makeBuffer("abcdefgh\nx\nabcdefgh");
    auto heads = [&] {
        std::vector<size_t> out;
        for (const Cursor& cursor : buffer.cursors())
        {
            out.push_back(cursor.head);
        }
        return out;
    };
    std::vector<size_t> expected = {5, 10, 16}; // column 5, the end of "x", column 5
    buffer.setCursor(5, false);
    buffer.addCursorBelow();
    buffer.addCursorBelow();
    CHECK(heads() == expected);
    buffer.setCursor(16, false);
    buffer.addCursorAbove();
    buffer.addCursorAbove();
    CHECK(heads() == expected);
}

TEST_CASE("buffer: cursors that meet become one")
{
    Buffer buffer = makeBuffer("abcdef");
    buffer.setCursor(2, false);
    buffer.addCursor(3);
    buffer.moveLeft(false); // 1 and 2
    buffer.moveLeft(false); // 0 and 1
    buffer.moveLeft(false); // both at 0
    CHECK(buffer.cursors().size() == 1);
    buffer.addCursor(4);
    buffer.moveToEnd(false);
    CHECK(buffer.cursors().size() == 1);
}

TEST_CASE("buffer: two cursors deleting overlapping words")
{
    Buffer buffer = makeBuffer("one twothree four");
    buffer.setCursor(7, false); // after "two"
    buffer.addCursor(12);       // after "three"
    buffer.deleteWordBackward();
    CHECK(textOf(buffer) == "one  four");
    checkCursors(buffer);
}

TEST_CASE("buffer: typing is undone a run at a time")
{
    FakeClock clock;
    Buffer buffer = makeBuffer("", &clock);
    for (char c : "abc"sv)
    {
        buffer.type(std::string(1, c));
        clock.advance(100ms);
    }
    clock.advance(2s); // a pause: a new group
    buffer.type("d");
    buffer.type("e");
    CHECK(buffer.undoGroupCount() == 2);
    buffer.undo();
    CHECK(textOf(buffer) == "abc");
    buffer.undo();
    CHECK(textOf(buffer) == "");
    CHECK(!buffer.modified());
    buffer.redo();
    buffer.redo();
    CHECK(textOf(buffer) == "abcde");
    CHECK(head(buffer) == 5);
}

TEST_CASE("buffer: moving, deleting or pasting starts a new undo group")
{
    FakeClock clock;
    Buffer buffer = makeBuffer("", &clock);
    buffer.type("ab");
    buffer.moveLeft(false);
    buffer.type("X"); // after a move: new group
    buffer.deleteBackward();
    buffer.deleteBackward(); // deleting: one group of its own
    buffer.type("Y");        // back to typing: new group
    buffer.paste("P");       // its own group
    buffer.type("Z");        // new group again
    CHECK(textOf(buffer) == "YPZb");
    CHECK(buffer.undoGroupCount() == 6);
    buffer.undo();
    CHECK(textOf(buffer) == "YPb");
    buffer.undo();
    CHECK(textOf(buffer) == "Yb");
    buffer.undo();
    CHECK(textOf(buffer) == "b");
    buffer.undo();
    CHECK(textOf(buffer) == "aXb");
    CHECK(head(buffer) == 2); // the cursors come back too
    buffer.undo();
    CHECK(textOf(buffer) == "ab");
    CHECK(head(buffer) == 1);
}

TEST_CASE("buffer: a new edit after undo drops the redo")
{
    Buffer buffer = makeBuffer("");
    buffer.type("a");
    buffer.newline();
    buffer.undo();
    CHECK(buffer.canRedo());
    buffer.type("b");
    CHECK(!buffer.canRedo());
}

TEST_CASE("buffer: saved state survives undo and redo")
{
    FakeClock clock;
    Buffer buffer = makeBuffer("x", &clock);
    CHECK(!buffer.modified());
    buffer.moveToEnd(false);
    buffer.type("a");
    Buffer::SaveSnapshot snapshot = buffer.snapshotForSave("/tmp/osmium-saved.txt");
    CHECK(snapshot.text.text() == "xa");
    buffer.type("b"); // straight after a save: not joined to the saved group
    buffer.markSaved(snapshot);
    CHECK(buffer.modified()); // "b" came after the snapshot
    CHECK(buffer.path() == "/tmp/osmium-saved.txt");
    buffer.undo();
    CHECK(textOf(buffer) == "xa");
    CHECK(!buffer.modified());
    buffer.undo();
    CHECK(buffer.modified());
    buffer.redo();
    CHECK(!buffer.modified());
}

TEST_CASE("buffer: copying several selections, and word and line ranges")
{
    Buffer buffer = makeBuffer("alpha beta\ngamma");
    buffer.setSelection(0, 5);
    CHECK(buffer.selectedText() == "alpha");
    CHECK(buffer.wordRangeAt(7).start == 6);
    CHECK(buffer.wordRangeAt(7).end == 10);
    CHECK(buffer.wordRangeAt(10).start == 6); // at the line's end: the word before
    CHECK(buffer.lineRangeAt(3).end == 11);  // with its line break
    buffer.setSelection(6, 10);
    buffer.addCursor(11);
    buffer.moveLineEnd(true);
    CHECK(buffer.selectedText() == "beta\ngamma");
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
    buffer.moveToEnd(false);
    buffer.type("cdef");
    CHECK(buffer.widestLine() == 6);
    buffer.paste("\n\t\tx"); // a tab-expanded line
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
    const char* typed[] = {"x", "yz", "\xc3\xa9", "\xf0\x9f\x98\x80", "\t", " ", "{}", "line\nbreak", "\r\n"};

    std::vector<std::string> texts = {textOf(buffer)}; // after each undo group
    for (int step = 0; step < 3000; ++step)
    {
        clock.advance(2s); // every edit its own group, so each can be checked
        size_t groupsBefore = buffer.undoGroupCount();
        std::vector<Cursor> before(buffer.cursors().begin(), buffer.cursors().end());
        std::string model = textOf(buffer);
        int kind = std::uniform_int_distribution<int>(0, 13)(random);
        switch (kind)
        {
        case 0: buffer.moveLeft(random() % 2); break;
        case 1: buffer.moveRight(random() % 2); break;
        case 2: buffer.moveWordLeft(random() % 2); break;
        case 3: buffer.moveWordRight(random() % 2); break;
        case 4: buffer.moveLines(static_cast<long>(random() % 5) - 2, random() % 2); break;
        case 5:
            buffer.setCursor(buffer.offsetAtColumn(random() % buffer.text().lineCount(), random() % 30), false);
            break;
        case 6:
            if (buffer.cursors().size() < 6)
            {
                buffer.addCursor(buffer.offsetAtColumn(random() % buffer.text().lineCount(), random() % 30));
            }
            break;
        case 7: buffer.keepPrimaryCursor(); break;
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
            buffer.type(text);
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
            backward ? buffer.deleteBackward() : buffer.deleteForward();
            for (auto r = ranges.rbegin(); r != ranges.rend(); ++r)
            {
                model.erase(r->first, r->second - r->first);
            }
            CHECK(textOf(buffer) == model);
            break;
        }
        case 12: buffer.newline(); break;
        case 13: buffer.paste(buffer.selectedText().empty() ? "paste" : buffer.selectedText()); break;
        }
        checkCursors(buffer);
        REQUIRE(buffer.text().checkInvariants() == "");
        if (buffer.undoGroupCount() > groupsBefore)
        {
            texts.push_back(textOf(buffer));
        }
    }
    REQUIRE(buffer.undoGroupCount() == texts.size() - 1);
    for (size_t i = texts.size() - 1; i > 0; --i)
    {
        REQUIRE(buffer.undo());
        REQUIRE(textOf(buffer) == texts[i - 1]);
        checkCursors(buffer);
    }
    CHECK(!buffer.undo());
    CHECK(textOf(buffer) == start);
    CHECK(!buffer.modified());
    for (size_t i = 1; i < texts.size(); ++i)
    {
        REQUIRE(buffer.redo());
        REQUIRE(textOf(buffer) == texts[i]);
    }
    CHECK(!buffer.redo());
}

TEST_CASE("buffer: another tab width")
{
    Buffer buffer = makeBuffer("\tab\n\t\tx\r\nlong enough");
    buffer.setTabWidth(8);
    CHECK(buffer.tabWidth() == 8);
    CHECK(buffer.columnOf(1) == 8);
    CHECK(buffer.widestLine() == 17); // two tabs and the x
    buffer.setTabWidth(2);
    CHECK(buffer.columnOf(1) == 2);
    CHECK(buffer.widestLine() == 11); // shrinks too
    CHECK(!buffer.modified());
    buffer.setCursor(0, false);
    buffer.insertTab();
    CHECK(textOf(buffer).starts_with("  \t"));
}
