// Several tabs on one file: TextStates sharing a Buffer.

#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "TextHelpers.h"

#include <algorithm>
#include <memory>
#include <random>
#include <string>
#include <vector>

using namespace std::literals;
using namespace osmium::editor;
using namespace osmium::editor::testing;

TEST_CASE("tabs: another tab's caret stays on its text")
{
    Buffer buffer = makeBuffer("one two three");
    TextState a(buffer);
    TextState b(buffer);
    b.setCursor(8, false); // before "three"

    a.setCursor(4, false);
    a.type("new ");
    CHECK(textOf(buffer) == "one new two three");
    CHECK(head(b) == 12);
    a.moveToEnd(false);
    a.type("!"); // after it: nothing to do
    CHECK(head(b) == 12);
    a.setCursor(0, false);
    a.deleteWordForward();
    CHECK(textOf(buffer) == " new two three!");
    CHECK(head(b) == 9);
    // Its text goes away: the caret is left where it was.
    a.setSelection(5, 12);
    a.deleteBackward();
    CHECK(textOf(buffer) == " new ee!");
    CHECK(head(b) == 5);
    // Typed right at it: it stays in front.
    a.type("x");
    CHECK(head(a) == 6);
    CHECK(head(b) == 5);
}

TEST_CASE("tabs: a selection keeps its text when another tab types beside or inside it")
{
    Buffer buffer = makeBuffer("one two three");
    TextState a(buffer);
    TextState b(buffer);
    b.setSelection(7, 4); // "two", backwards
    a.setCursor(4, false);
    a.type("<");
    CHECK(b.selectedText() == "two");
    a.setCursor(8, false);
    a.type(">");
    CHECK(textOf(buffer) == "one <two> three");
    CHECK(b.selectedText() == "two");
    CHECK(b.primaryCursor().head < b.primaryCursor().anchor); // still backwards
    a.setCursor(6, false);
    a.type("-");
    CHECK(b.selectedText() == "t-wo");
    a.selectAll();
    a.deleteBackward();
    CHECK(!b.primaryCursor().hasSelection());
    CHECK(head(b) == 0);
}

TEST_CASE("tabs: carets that another tab's edit brings together become one")
{
    Buffer buffer = makeBuffer("abcdef");
    TextState a(buffer);
    TextState b(buffer);
    b.setCursor(2, false);
    b.addCursor(4);
    a.setSelection(1, 5);
    a.deleteBackward();
    CHECK(b.cursors().size() == 1);
    CHECK(head(b) == 1);
}

TEST_CASE("tabs: an edit that joins a CRLF doesn't leave another caret inside it")
{
    Buffer buffer = makeBuffer("a\rX\nb");
    TextState a(buffer);
    TextState b(buffer);
    b.setCursor(2, false); // between the '\r' and the X
    a.setSelection(2, 3);
    a.deleteBackward();
    CHECK(textOf(buffer) == "a\r\nb");
    CHECK(head(b) == 1);
    checkCursors(a);
    checkCursors(b);
}

TEST_CASE("tabs: undo is the file's, and goes to the change")
{
    Buffer buffer = makeBuffer("one two");
    TextState a(buffer);
    TextState b(buffer);
    a.setCursor(0, false);
    a.type("A");
    b.moveToEnd(false);
    b.type("B");
    CHECK(textOf(buffer) == "Aone twoB");
    CHECK(buffer.undoGroupCount() == 2); // typing in two tabs isn't one run
    CHECK(a.undo());                     // B's, from the other tab
    CHECK(textOf(buffer) == "Aone two");
    CHECK(head(a) == 8);
    CHECK(head(b) == 8);
    CHECK(b.undo());
    CHECK(textOf(buffer) == "one two");
    CHECK(head(b) == 0);
    CHECK(!a.undo());
    CHECK(!buffer.modified());
    CHECK(a.redo());
    CHECK(textOf(buffer) == "Aone two");
}

TEST_CASE("tabs: moving in one tab doesn't split up typing in another")
{
    Buffer buffer = makeBuffer("text");
    TextState a(buffer);
    TextState b(buffer);
    a.type("a");
    b.moveRight(false);
    a.type("b");
    CHECK(buffer.undoGroupCount() == 1);
    a.moveRight(false);
    a.type("c");
    CHECK(buffer.undoGroupCount() == 2);
}

TEST_CASE("tabs: a closed tab leaves the others and the undo history alone")
{
    Buffer buffer = makeBuffer("text");
    TextState a(buffer);
    auto b = std::make_unique<TextState>(buffer);
    b->type("b");
    b.reset();
    a.moveToEnd(false);
    a.type("a");
    CHECK(textOf(buffer) == "btexta");
    CHECK(a.undo());
    CHECK(a.undo());
    CHECK(textOf(buffer) == "text");
}

TEST_CASE("tabs: the lines in view stay in view when another tab edits above")
{
    Buffer buffer = makeBuffer("0\n1\n2\n3\n4\n5\n6\n7\n8\n9");
    TextState a(buffer);
    TextState b(buffer);
    b.scroll.line = 5.5;
    a.setCursor(2, false); // line 1
    a.paste("x\ny\n");
    CHECK(b.scroll.line == 7.5);
    CHECK(a.scroll.line == 0);
    a.undo();
    CHECK(b.scroll.line == 5.5);
    a.setCursor(14, false); // line 7, below the top
    a.newline();
    CHECK(b.scroll.line == 5.5);
    a.undo();
    a.setSelection(2, 16); // lines 1 to 7: the top line is among them
    a.deleteBackward();
    CHECK(b.scroll.line == 1);
}

// The other tab's carets, against a calculation of its own: each byte that
// goes or comes in front of a caret moves it by one.
TEST_CASE("tabs: random edits in one tab move another's carets by what changed in front of them")
{
    std::mt19937 random(11);
    Buffer buffer = makeBuffer("the quick brown fox\njumps over\n\nthe lazy dog\n");
    TextState a(buffer);
    TextState b(buffer);
    for (int step = 0; step < 3000; ++step)
    {
        size_t size = buffer.text().size();
        a.setCursor(random() % (size + 1), false);
        a.setCursor(std::min(size, head(a) + random() % 6), true);
        if (random() % 2 == 0)
        {
            a.addCursor(random() % (size + 1));
        }
        b.setCursor(random() % (size + 1), false);
        std::vector<Cursor> edited(a.cursors().begin(), a.cursors().end());
        size_t caret = head(b);
        std::string text = random() % 3 == 0 && size > 20 ? "" : random() % 2 == 0 ? "ab" : "c\nd\ne"; // never a line for each caret

        size_t expected = caret;
        for (const Cursor& c : edited)
        {
            expected -= std::min(caret, c.end()) - std::min(caret, c.start());
            bool inFront = c.hasSelection() ? c.end() <= caret : c.head < caret;
            expected += inFront ? text.size() : 0;
        }
        a.paste(text);
        REQUIRE(head(b) == expected);
        checkCursors(b);
    }
}

TEST_CASE("tabs: random edits from three tabs, then undo and redo all of it")
{
    std::mt19937 random(5);
    std::string start = "int main()\r\n{\n    return 0; // caf\xc3\xa9 \xe2\x86\x92 \xf0\x9f\x98\x80\n}\n\t\xff end";
    FakeClock clock;
    Buffer buffer = makeBuffer(start, &clock);
    TextState tabs[] = {TextState(buffer), TextState(buffer), TextState(buffer)};
    const char* typed[] = {"x", "\xc3\xa9", "\xf0\x9f\x98\x80", "\xc3", "\xa9", "\r", "\n", "line\nbreak"};
    std::vector<std::string> texts = {start}; // after each undo group
    for (int step = 0; step < 4000; ++step)
    {
        clock.advance(2s); // every edit its own group
        TextState& tab = tabs[random() % 3];
        size_t groups = buffer.undoGroupCount();
        switch (random() % 9)
        {
        case 0: tab.moveWordLeft(random() % 2); break;
        case 1: tab.moveWordRight(random() % 2); break;
        case 2: tab.moveLines(static_cast<long>(random() % 5) - 2, random() % 2); break;
        case 3:
            if (tab.cursors().size() < 5)
            {
                tab.addCursor(buffer.offsetAtColumn(random() % buffer.text().lineCount(), random() % 30));
            }
            break;
        case 4: tab.keepPrimaryCursor(); break;
        case 5: tab.deleteBackward(); break;
        case 6: tab.deleteWordForward(); break;
        default: tab.type(typed[random() % std::size(typed)]); break;
        }
        for (const TextState& each : tabs)
        {
            checkCursors(each);
        }
        if (buffer.undoGroupCount() > groups)
        {
            texts.push_back(textOf(buffer));
        }
    }
    REQUIRE(buffer.undoGroupCount() == texts.size() - 1);
    for (size_t i = texts.size() - 1; i > 0; --i)
    {
        REQUIRE(tabs[random() % 3].undo());
        REQUIRE(textOf(buffer) == texts[i - 1]);
        for (const TextState& each : tabs)
        {
            checkCursors(each);
        }
    }
    CHECK(!buffer.modified());
    for (size_t i = 1; i < texts.size(); ++i)
    {
        REQUIRE(tabs[random() % 3].redo());
        REQUIRE(textOf(buffer) == texts[i]);
        for (const TextState& each : tabs)
        {
            checkCursors(each);
        }
    }
    CHECK(!buffer.canRedo());
}

// --- Column selection -------------------------------------------------------------

namespace {

struct Columns
{
    Buffer buffer;
    TextState state{buffer};
    explicit Columns(std::string_view text, LineEnding ending = LineEnding::Lf) : buffer(makeBuffer(text, nullptr, ending))
    {
    }
    std::string pasted(LineColumn at, std::string_view text)
    {
        state.setCursor(buffer.offsetAtColumn(at.line, static_cast<double>(at.column)), false);
        state.pasteColumns(text);
        checkCursors(state);
        return textOf(buffer);
    }
};

} // namespace

TEST_CASE("columns: a cursor on each line that reaches them")
{
    Columns c("abcdef\nab\nabcd\n\nabc");
    c.state.selectColumns({0, 3}, {4, 5});
    CHECK(c.state.cursors().size() == 3);
    CHECK(c.state.selectedText() == "de\n\nd\n\n");
    CHECK(c.state.columnsHead() == LineColumn{4, 5});
    c.state.type("_");
    CHECK(textOf(c.buffer) == "abc_f\nab\nabc_\n\nabc_");
    CHECK(!c.state.columnsHead());
    // Upwards and to the left: the first one is the one to look at.
    c.state.selectColumns({4, 2}, {0, 0});
    CHECK(head(c.state) == 0);
    CHECK(c.state.primaryCursor().anchor == 2);
    CHECK(c.state.cursors().size() == 5);
    // None reach it.
    c.state.selectColumns({3, 7}, {4, 9});
    CHECK(c.state.cursors().size() == 1);
    CHECK(head(c.state) == c.buffer.text().size());
    checkCursors(c.state);
}

TEST_CASE("columns: by keys")
{
    Columns c("abcdef\na\nabcdef\nabc");
    c.state.setCursor(4, false);
    c.state.growColumns(1, 0);
    CHECK(c.state.cursors().size() == 1); // the next line is too short, but it goes on
    c.state.growColumns(1, 0);
    c.state.growColumns(0, -1);
    CHECK(c.state.selectedText() == "d\n\nd");
    c.state.growColumns(0, 5);
    CHECK(c.state.columnsHead() == LineColumn{2, 6}); // as far as the longest
    c.state.growColumns(9, 0);
    CHECK(c.state.columnsHead()->line == 3);
    CHECK(c.state.selectedText() == "ef\n\nef");
    c.state.growColumns(-9, 0);
    CHECK(c.state.selectedText() == "ef");
    // From an ordinary selection's two ends; and after any other move, anew.
    c.state.setSelection(1, 12);
    c.state.growColumns(0, 1);
    CHECK(c.state.selectedText() == "bcd\n\nbcd");
    c.state.moveRight(false);
    CHECK(!c.state.columnsHead());
    c.state.keepPrimaryCursor();
    c.state.growColumns(0, 1);
    CHECK(c.state.cursors().size() == 1);
}

TEST_CASE("columns: pasted into the lines there are")
{
    CHECK(Columns("abcd\nabcd\nabcd").pasted({0, 2}, "1\n22") == "ab1 cd\nab22cd\nabcd");
    CHECK(Columns("abcd\na\n\nabcd").pasted({0, 2}, "1\n2\n\n4") == "ab1cd\na 2\n\nab4cd");
    CHECK(Columns("ab").pasted({0, 2}, "1\n2\n\n4") == "ab1\n  2\n\n  4");
    CHECK(Columns("ab", LineEnding::Crlf).pasted({0, 1}, "1\r\n2") == "a1b\r\n 2");

    // It takes the selection's place, as one step.
    Columns c("abcd\nabcd\nabcd");
    c.state.setSelection(2, 7);
    c.state.pasteColumns("1\n2");
    CHECK(textOf(c.buffer) == "ab1cd\nab2cd");
    CHECK(c.state.cursors().size() == 1);
    CHECK(head(c.state) == 9);
    c.state.undo();
    CHECK(textOf(c.buffer) == "abcd\nabcd\nabcd");
    CHECK(c.state.primaryCursor().hasSelection());
    CHECK(!c.buffer.canUndo());
    c.state.redo();
    CHECK(textOf(c.buffer) == "ab1cd\nab2cd");
    CHECK(head(c.state) == 9);
    c.state.type("x");
    CHECK(textOf(c.buffer) == "ab1cd\nab2xcd");
}

TEST_CASE("columns: copied and pasted to as many cursors")
{
    Columns c("abc\n\nabc");
    c.state.selectColumns({0, 1}, {2, 2});
    std::string copied = c.state.selectedText();
    CHECK(copied == "b\n\nb");
    c.state.selectColumns({0, 3}, {2, 3});
    c.state.pasteColumns(copied);
    CHECK(textOf(c.buffer) == "abcb\n\nabcb");
}
