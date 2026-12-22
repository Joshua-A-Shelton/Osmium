// Panes and their tabs. (FileSessionTests.cpp has what one pane does.)

#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "WorkspaceFixture.h"

#include <algorithm>
#include <random>
#include <string>
#include <vector>

using namespace osmium::editor;
using osmium::editor::testing::Fixture;

namespace {

// Every pane's tabs, from left to right and top to bottom, the focused one
// in brackets: "ab [c]".
std::string show(const Workspace& workspace)
{
    std::string out;
    for (uint64_t number : workspace.layout().panes())
    {
        const Pane& pane = *workspace.findPane(number);
        std::string tabs = Fixture::tabsOf(pane);
        out += (out.empty() ? "" : " ") + (&pane == &workspace.focusedPane() ? "[" + tabs + "]" : tabs);
    }
    return out;
}

} // namespace

TEST_CASE("workspace: splitting shows the same file at the same place")
{
    Fixture f;
    f.workspace.split(Side::Right); // nothing open: nothing to split
    CHECK(f.workspace.panes().size() == 1);
    f.load("ab");
    f.type("123");
    f.workspace.activeTab()->state.scroll.line = 4;
    Tab* old = f.workspace.activeTab();
    f.workspace.split(Side::Right);
    CHECK(show(f.workspace) == "ab [b]");
    Tab* fresh = f.workspace.activeTab();
    CHECK(fresh != old);
    CHECK(&fresh->file == &old->file);
    CHECK(fresh->state.primaryCursor().head == 3);
    CHECK(fresh->state.scroll.line == 4);
    // One text, each with its own caret.
    f.type("4");
    CHECK(old->state.buffer().text().text() == "1234B");
    CHECK(old->state.primaryCursor().head == 3);
    CHECK(f.asked == 0);
}

TEST_CASE("workspace: files open in the focused pane, and open ones are shown where they are")
{
    Fixture f;
    f.load("ab");
    f.workspace.split(Side::Down);
    f.load("c");
    CHECK(show(f.workspace) == "ab [bc]");
    f.load("a"); // only in the other pane
    CHECK(show(f.workspace) == "[ab] bc");
    CHECK(f.text() == "A");
    f.load("b"); // in both: the focused one's
    CHECK(show(f.workspace) == "[ab] bc");
    CHECK(f.text() == "B");
    CHECK(f.session.files().size() == 3);
}

TEST_CASE("workspace: moving the focus goes to the neighbor used last")
{
    Fixture f;
    f.load("a");
    uint64_t left = f.workspace.focusedPane().number;
    f.workspace.split(Side::Right);
    uint64_t top = f.workspace.focusedPane().number;
    f.workspace.split(Side::Down);
    uint64_t bottom = f.workspace.focusedPane().number;
    f.workspace.focusSide(Side::Left);
    CHECK(f.workspace.focusedPane().number == left);
    f.workspace.focusSide(Side::Right);
    CHECK(f.workspace.focusedPane().number == bottom);
    f.workspace.focusSide(Side::Up);
    f.workspace.focusSide(Side::Up); // nothing further up
    CHECK(f.workspace.focusedPane().number == top);
    f.workspace.focusSide(Side::Left);
    f.workspace.focusSide(Side::Right);
    CHECK(f.workspace.focusedPane().number == top);
    int changes = f.activeChanges;
    f.workspace.focusPane(top); // has it already
    CHECK(f.activeChanges == changes);
}

TEST_CASE("workspace: Ctrl+Tab stays in the focused pane")
{
    Fixture f;
    f.load("ab");
    f.workspace.split(Side::Right);
    f.load("c");
    f.workspace.switchRecent(true);
    CHECK(f.text() == "B");
    f.workspace.switchRecent(true);
    CHECK(f.text() == "C");
    f.workspace.switchRecent(true); // b, and then a click elsewhere ends it
    f.workspace.focusSide(Side::Left);
    CHECK(f.text() == "B");
    f.workspace.focusSide(Side::Right);
    f.workspace.closeTab(f.workspace.activeTab()->number);
    CHECK(f.text() == "C");
}

TEST_CASE("workspace: a moved tab keeps its state, and an emptied pane closes")
{
    Fixture f;
    f.load("abc");
    f.type("12");
    Tab* moved = f.workspace.activeTab();
    f.workspace.moveTab(Side::Right); // no pane there: a new one
    CHECK(show(f.workspace) == "ab [c]");
    CHECK(f.workspace.activeTab() == moved);
    CHECK(moved->state.primaryCursor().head == 2);
    f.workspace.moveTab(Side::Right); // a new pane for its only tab: no change
    CHECK(show(f.workspace) == "ab [c]");
    f.workspace.moveTab(Side::Left);
    CHECK(show(f.workspace) == "[abc]");
    CHECK(f.workspace.activeTab() == moved);
    CHECK(f.asked == 0);
    CHECK(f.text() == "12C");
}

TEST_CASE("workspace: a tab dropped among its own pane's tabs")
{
    Fixture f;
    f.load("abc");
    Workspace& w = f.workspace;
    uint64_t pane = w.focusedPane().number;
    uint64_t a = f.tab(0);
    uint64_t c = f.tab(2);
    w.moveTabTo(a, pane, 2); // in front of c
    CHECK(show(w) == "[bac]");
    CHECK(f.text() == "A"); // and it's the active one
    w.moveTabTo(a, pane, 3); // last
    CHECK(show(w) == "[bca]");
    w.moveTabTo(a, pane, 0);
    CHECK(show(w) == "[abc]");
    w.moveTabTo(a, pane, 0); // on either side of itself: it stays
    w.moveTabTo(a, pane, 1);
    CHECK(show(w) == "[abc]");
    w.moveTabTo(c, pane, 99);
    CHECK(show(w) == "[abc]");
    w.moveTabTo(12345, pane, 0); // no such tab, or pane
    w.moveTabTo(a, 12345, 0);
    CHECK(show(w) == "[abc]");
}

TEST_CASE("workspace: a tab dropped on another pane, or on an edge")
{
    Fixture f;
    f.load("abc");
    f.type("12");
    Workspace& w = f.workspace;
    uint64_t left = w.focusedPane().number;
    Tab* c = w.activeTab();
    w.moveTabBeside(c->number, left, Side::Down);
    CHECK(show(w) == "ab [c]");
    uint64_t below = w.focusedPane().number;
    uint64_t b = w.findPane(left)->tabs[1]->number;
    w.moveTabTo(b, below, 0);
    CHECK(show(w) == "a [bc]");
    w.moveTabBeside(w.findPane(left)->tabs[0]->number, left, Side::Right); // its only tab: no change
    CHECK(show(w) == "a [bc]");
    w.moveTabTo(w.findPane(left)->tabs[0]->number, below, 1); // the emptied pane closes
    CHECK(show(w) == "[bac]");
    // The only tab of one pane, to the edge of another.
    w.moveTabBeside(b, below, Side::Right);
    CHECK(show(w) == "ac [b]");
    w.moveTabBeside(b, below, Side::Left);
    CHECK(show(w) == "[b] ac");
    w.activate(c->number);
    CHECK(w.activeTab() == c); // the same tab all along
    CHECK(c->state.primaryCursor().head == 2);
    CHECK(f.asked == 0);
}

TEST_CASE("workspace: closing asks only at a file's last tab")
{
    Fixture f;
    f.load("a");
    f.type("1");
    f.workspace.split(Side::Right);
    f.workspace.closeTab(f.workspace.activeTab()->number);
    CHECK(f.asked == 0);
    CHECK(show(f.workspace) == "[a]");
    CHECK(f.text() == "1A");
    f.answers = {UnsavedChoice::Cancel, UnsavedChoice::Discard};
    f.workspace.closeTab(f.workspace.activeTab()->number);
    CHECK(show(f.workspace) == "[a]");
    f.workspace.closeTab(f.workspace.activeTab()->number);
    CHECK(show(f.workspace) == "[]");
    CHECK(f.session.files().empty());
}

TEST_CASE("workspace: a file split while it's closing stays open in the new tab")
{
    Fixture f;
    uint64_t first = f.load("a");
    f.type("1");
    f.save();
    f.workspace.closeTab(first); // waits for the save
    f.workspace.split(Side::Right);
    uint64_t second = f.workspace.activeTab()->number;
    SUBCASE("the first closes")
    {
        f.runAll();
        CHECK(show(f.workspace) == "[a]");
        CHECK(f.workspace.activeTab()->number == second);
    }
    SUBCASE("the second is closed too, before the save is done")
    {
        f.workspace.closeTab(first); // at once, as it's not the last any more
        CHECK(show(f.workspace) == "[a]");
        f.workspace.closeTab(second);
        f.runAll();
        CHECK(show(f.workspace) == "[]");
        CHECK(f.session.files().empty());
    }
    CHECK(f.asked == 0);
    CHECK(f.onDisk("a") == "1A");
}

TEST_CASE("workspace: quitting shows each file it asks about, whichever pane it's in")
{
    Fixture f;
    f.load("ab");
    f.type("1");
    f.workspace.moveTab(Side::Right);
    f.workspace.focusSide(Side::Left);
    f.answers = {UnsavedChoice::Cancel};
    f.session.whenAllHandled([] { FAIL("cancelled"); });
    CHECK(f.asked == 1);
    CHECK(f.text() == "1B");
    CHECK(show(f.workspace) == "a [b]");
}

TEST_CASE("workspace: random opening, splitting, moving and closing")
{
    Fixture f;
    std::mt19937 random(9);
    for (int step = 0; step < 4000; ++step)
    {
        const Side sides[] = {Side::Left, Side::Right, Side::Up, Side::Down};
        Side side = sides[random() % 4];
        Workspace& w = f.workspace;
        switch (random() % 11)
        {
        case 0:
        case 1: f.load(std::string(1, "abc"[random() % 3])); break;
        case 2:
            if (w.panes().size() < 8)
            {
                w.split(side);
            }
            break;
        case 3: w.moveTab(side); break;
        case 4: w.focusSide(side); break;
        case 5: w.switchRecent(random() % 2); break;
        case 6: w.finishSwitch(); break;
        case 7:
        case 8:
        {
            const Pane& from = *w.panes()[random() % w.panes().size()];
            uint64_t to = w.panes()[random() % w.panes().size()]->number;
            if (!from.tabs.empty())
            {
                uint64_t tab = from.tabs[random() % from.tabs.size()]->number;
                random() % 2 && w.panes().size() < 8 ? w.moveTabBeside(tab, to, side)
                                                     : w.moveTabTo(tab, to, random() % 5);
            }
            break;
        }
        default:
        {
            const Pane& pane = *w.panes()[random() % w.panes().size()];
            if (!pane.tabs.empty())
            {
                w.closeTab(pane.tabs[random() % pane.tabs.size()]->number);
            }
        }
        }

        // The layout and the panes agree; no pane is empty unless it's the
        // only one; and exactly the files with tabs are open.
        std::vector<uint64_t> placed = w.layout().panes();
        REQUIRE(placed.size() == w.panes().size());
        std::vector<uint64_t> shown;
        for (const auto& pane : w.panes())
        {
            REQUIRE(std::ranges::contains(placed, pane->number));
            REQUIRE((!pane->tabs.empty() || w.panes().size() == 1));
            REQUIRE((pane->activeTab() != nullptr) == !pane->tabs.empty());
            REQUIRE(pane->recent.size() == pane->tabs.size());
            for (const auto& tab : pane->tabs)
            {
                REQUIRE(std::ranges::contains(pane->recent, tab->number));
                shown.push_back(tab->file.number);
            }
        }
        std::ranges::sort(shown);
        shown.erase(std::ranges::unique(shown).begin(), shown.end());
        REQUIRE(shown.size() == f.session.files().size());
        for (uint64_t file : shown)
        {
            REQUIRE(f.session.find(file) != nullptr);
        }
    }
    CHECK(f.asked == 0);
}
