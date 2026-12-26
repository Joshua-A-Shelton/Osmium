// Panes and their tabs. (FileSessionTests.cpp has what one pane does.)

#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "WorkspaceFixture.h"

#include <algorithm>
#include <random>
#include <string>
#include <utility>
#include <vector>

using namespace osmium::editor;
using osmium::editor::testing::Fixture;

namespace {

// Every pane's tabs, from left to right and top to bottom, the focused one
// in brackets, and a line between windows: "ab [c] | d". A panel is a "#".
std::string show(const Workspace& workspace)
{
    std::string out;
    for (const auto& window : workspace.windows())
    {
        out += &window != &workspace.windows().front() ? " | " : "";
        bool first = true;
        for (uint64_t number : window->layout.panes())
        {
            const Pane& pane = *workspace.findPane(number);
            std::string tabs = Fixture::tabsOf(pane);
            out += (std::exchange(first, false) ? "" : " ") + (&pane == &workspace.focusedPane() ? "[" + tabs + "]" : tabs);
        }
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
    f.workspace.activeTab()->view()->state.scroll.line = 4;
    Tab* old = f.workspace.activeTab();
    f.workspace.split(Side::Right);
    CHECK(show(f.workspace) == "ab [b]");
    Tab* fresh = f.workspace.activeTab();
    CHECK(fresh != old);
    CHECK(&fresh->view()->file == &old->view()->file);
    CHECK(fresh->view()->state.primaryCursor().head == 3);
    CHECK(fresh->view()->state.scroll.line == 4);
    // One text, each with its own caret.
    f.type("4");
    CHECK(old->view()->state.buffer().text().text() == "1234B");
    CHECK(old->view()->state.primaryCursor().head == 3);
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
    CHECK(moved->view()->state.primaryCursor().head == 2);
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
    CHECK(c->view()->state.primaryCursor().head == 2);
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

TEST_CASE("workspace: a tab moves to a new window with its state, and back")
{
    Fixture f;
    f.workspace.moveTabToNewWindow(f.workspace.focusedPane().active); // nothing open: nothing to move
    CHECK(f.workspace.windows().size() == 1);
    f.load("ab");
    f.type("1");
    Tab* tab = f.workspace.activeTab();
    f.workspace.moveTabToNextWindow(); // there's no other
    CHECK(show(f.workspace) == "[ab]");
    f.workspace.moveTabToNewWindow(f.workspace.focusedPane().active);
    CHECK(show(f.workspace) == "a | [b]");
    CHECK(f.workspace.activeTab() == tab);
    CHECK(f.text() == "1B");
    CHECK(f.workspace.focusedWindow() != f.workspace.mainWindow());
    f.workspace.moveTabToNewWindow(f.workspace.focusedPane().active); // alone in one already
    CHECK(show(f.workspace) == "a | [b]");
    f.load("c"); // where the focus is
    CHECK(show(f.workspace) == "a | [bc]");
    f.load("a"); // open in the other window
    CHECK(show(f.workspace) == "[a] | bc");
    // The main window stays when its last tab goes, a document window doesn't.
    f.workspace.moveTabToNextWindow();
    CHECK(show(f.workspace) == " | [bca]");
    f.workspace.moveTabToNextWindow();
    f.workspace.focusWindow(f.workspace.windows()[1]->number);
    CHECK(f.text() == "C");
    f.workspace.moveTabToNextWindow();
    CHECK(show(f.workspace) == "[ac] | b");
    f.workspace.focusWindow(f.workspace.windows()[1]->number);
    f.workspace.moveTabToNextWindow();
    CHECK(show(f.workspace) == "[acb]");
    CHECK(f.workspace.activeTab() == tab);
    CHECK(f.asked == 0);
}

TEST_CASE("workspace: panes stay within their window")
{
    Fixture f;
    f.load("ab");
    f.workspace.moveTabToNewWindow(f.workspace.focusedPane().active);
    f.workspace.focusSide(Side::Left); // no pane there in this window
    CHECK(show(f.workspace) == "a | [b]");
    f.workspace.split(Side::Right);
    CHECK(show(f.workspace) == "a | b [b]");
    f.workspace.focusSide(Side::Left);
    CHECK(show(f.workspace) == "a | [b] b");
    // Each window remembers which of its panes had the focus.
    uint64_t second = f.workspace.focusedWindow();
    f.workspace.focusWindow(f.workspace.mainWindow());
    CHECK(show(f.workspace) == "[a] | b b");
    f.workspace.focusWindow(second);
    CHECK(show(f.workspace) == "a | [b] b");
}

TEST_CASE("workspace: closing a window asks about files that are open nowhere else")
{
    Fixture f;
    f.load("ab");
    f.type("1");
    f.workspace.split(Side::Right);
    f.workspace.moveTabToNewWindow(f.workspace.focusedPane().active); // b, in both
    f.load("c");
    f.type("2");
    CHECK(show(f.workspace) == "ab | [bc]");
    uint64_t window = f.workspace.focusedWindow();
    SUBCASE("cancel")
    {
        f.answers = {UnsavedChoice::Cancel};
        f.workspace.closeWindow(window);
        CHECK(show(f.workspace) == "ab | [bc]");
    }
    SUBCASE("discard")
    {
        f.answers = {UnsavedChoice::Discard};
        f.workspace.closeWindow(window);
        CHECK(show(f.workspace) == "[ab]");
        CHECK(f.session.files().size() == 2);
        CHECK(f.onDisk("c") == "C");
    }
    SUBCASE("save")
    {
        f.answers = {UnsavedChoice::Save};
        f.workspace.closeWindow(window);
        CHECK(show(f.workspace) == "ab | [bc]"); // until it's saved
        f.runAll();
        CHECK(show(f.workspace) == "[ab]");
        CHECK(f.onDisk("c") == "2C");
    }
    SUBCASE("save, and the other tab on b is closed meanwhile")
    {
        f.answers = {UnsavedChoice::Save, UnsavedChoice::Cancel};
        f.workspace.closeWindow(window);
        f.workspace.focusWindow(f.workspace.mainWindow());
        f.workspace.closeTab(f.tab(1));
        f.runAll(); // now b's changes would be lost too
        CHECK(f.asked == 2);
        CHECK(show(f.workspace) == "a | [bc]");
        return;
    }
    CHECK(f.asked == 1);
}

TEST_CASE("workspace: a window that can't be shown gives its tabs to the main one")
{
    Fixture f;
    f.load("abc");
    f.workspace.moveTabToNewWindow(f.workspace.focusedPane().active);
    f.workspace.split(Side::Down);
    f.workspace.mergeIntoMain(f.workspace.focusedWindow());
    CHECK(show(f.workspace) == "[abcc]");
    f.workspace.closeWindow(f.workspace.mainWindow()); // that's quitting, not this
    CHECK(show(f.workspace) == "[abcc]");
}

TEST_CASE("workspace: a panel starts at the left, and files open beside it")
{
    Fixture f;
    Workspace& w = f.workspace;
    w.focusPanel(PanelKind::Files);
    CHECK(show(w) == "[#] ");
    CHECK(w.fileTab() == nullptr);
    f.load("a");
    CHECK(show(w) == "# [a]");
    w.focusPanel(PanelKind::Files);
    CHECK(show(w) == "[#] a");
    REQUIRE(w.fileTab() != nullptr);
    CHECK(w.fileTab()->view()->file.buffer.path().filename() == "a");
    w.split(Side::Down); // there's only one of each panel
    CHECK(show(w) == "[#] a");
    f.load("b");
    CHECK(show(w) == "# [ab]");
    // The last file goes: its pane stays, and the panel doesn't get the focus.
    w.closeTab(f.tab(0));
    w.closeTab(f.tab(0));
    CHECK(show(w) == "# []");
    CHECK(f.session.files().empty());
}

TEST_CASE("workspace: a hidden panel comes back where it was")
{
    Fixture f;
    Workspace& w = f.workspace;
    f.load("ab");
    w.togglePanel(PanelKind::Files);
    CHECK(show(w) == "# [ab]"); // the focus stays
    SUBCASE("in a pane of its own")
    {
        w.focusPanel(PanelKind::Files);
        w.togglePanel(PanelKind::Files);
        CHECK(show(w) == "[ab]");
        w.moveTab(Side::Down);
        w.togglePanel(PanelKind::Files);
        CHECK(show(w) == "# a [b]");
        w.closeTab(w.findPanel(PanelKind::Files)->number); // its ×: the same
        CHECK(show(w) == "a [b]");
        w.focusPanel(PanelKind::Files);
        CHECK(show(w) == "[#] a b");
        w.focusFiles();
        CHECK(show(w) == "# a [b]");
    }
    SUBCASE("among other tabs")
    {
        uint64_t files = w.focusedPane().number;
        w.moveTabTo(w.findPanel(PanelKind::Files)->number, files, 1);
        CHECK(show(w) == "[a#b]");
        CHECK(w.fileTab()->view()->file.buffer.path().filename() == "b");
        w.togglePanel(PanelKind::Files);
        CHECK(show(w) == "[ab]");
        CHECK(f.text() == "B");
        w.togglePanel(PanelKind::Files);
        CHECK(show(w) == "[a#b]");
        w.focusFiles();
        CHECK(f.text() == "B");
        w.togglePanel(PanelKind::Files); // behind b: brought to the front, not hidden
        CHECK(show(w) == "[a#b]");
        CHECK(w.activeTab()->panel() != nullptr);
        w.closeTab(f.tab(2)); // the last active one: it's a's turn
        CHECK(w.fileTab()->view()->file.buffer.path().filename() == "a");
        w.togglePanel(PanelKind::Files);
        w.closeTab(f.tab(0));
        w.togglePanel(PanelKind::Files); // not into the empty pane
        CHECK(show(w) == "# []");
    }
    SUBCASE("in a window that's gone meanwhile")
    {
        w.moveTabToNewWindow(w.findPanel(PanelKind::Files)->number);
        CHECK(show(w) == "ab | [#]");
        w.closeWindow(w.focusedWindow());
        CHECK(show(w) == "[ab]");
        w.togglePanel(PanelKind::Files);
        CHECK(show(w) == "# [ab]");
    }
    CHECK(f.asked == 0);
}

TEST_CASE("workspace: a second panel starts as a tab beside the first")
{
    Fixture f;
    Workspace& w = f.workspace;
    f.load("a");
    SUBCASE("which is there")
    {
        w.showPanel(PanelKind::Files);
        w.focusPanel(PanelKind::Search);
        CHECK(show(w) == "[##] a");
        CHECK(*w.activeTab()->panel() == PanelKind::Search);
        CHECK(w.focusedPane().tabs[0]->panel()[0] == PanelKind::Files);
    }
    SUBCASE("which is hidden")
    {
        w.showPanel(PanelKind::Files);
        w.hidePanel(PanelKind::Files);
        w.focusPanel(PanelKind::Search);
        CHECK(show(w) == "[#] a");
        w.showPanel(PanelKind::Files);
        CHECK(show(w) == "[##] a");
    }
    SUBCASE("and there's no other")
    {
        w.showPanel(PanelKind::Search);
        CHECK(show(w) == "# [a]");
        w.showPanel(PanelKind::Files);
        CHECK(show(w) == "## [a]");
        // From then on, each has a place of its own.
        w.moveTabBeside(w.findPanel(PanelKind::Search)->number, w.fileTab() ? w.panes()[0]->number : 0, Side::Right);
        w.togglePanel(PanelKind::Search);
        w.togglePanel(PanelKind::Search);
        CHECK(w.panes().size() == 3);
    }
}

TEST_CASE("workspace: the Problems panel starts below, and keeps to itself")
{
    Fixture f;
    Workspace& w = f.workspace;
    f.load("a");
    auto isBelow = [&] {
        uint64_t problems = 0;
        for (const auto& pane : w.panes())
        {
            problems = pane->find(w.findPanel(PanelKind::Problems)->number) ? pane->number : problems;
        }
        return w.layout(w.mainWindow()).neighbors(problems, Side::Down).empty() &&
               !w.layout(w.mainWindow()).neighbors(problems, Side::Up).empty();
    };
    SUBCASE("before the others")
    {
        w.showPanel(PanelKind::Problems);
        CHECK(show(w) == "[a] #");
        CHECK(isBelow());
        w.showPanel(PanelKind::Files); // not beside it
        CHECK(show(w) == "# [a] #");
        w.showPanel(PanelKind::Search);
        CHECK(show(w) == "## [a] #");
    }
    SUBCASE("after them, and while they're hidden")
    {
        w.showPanel(PanelKind::Files);
        w.showPanel(PanelKind::Problems);
        CHECK(show(w) == "# [a] #");
        CHECK(isBelow());
        w.hidePanel(PanelKind::Problems);
        w.hidePanel(PanelKind::Files);
        w.showPanel(PanelKind::Problems);
        CHECK(show(w) == "[a] #");
        CHECK(isBelow());
        w.hidePanel(PanelKind::Problems);
        w.showPanel(PanelKind::Search);
        CHECK(show(w) == "# [a]");
    }
}

TEST_CASE("workspace: the Problems and References panels start beside each other")
{
    Fixture f;
    Workspace& w = f.workspace;
    f.load("a");
    w.showPanel(PanelKind::Files);
    auto first = PanelKind::Problems;
    auto second = PanelKind::References;
    SUBCASE("one way")
    {
    }
    SUBCASE("or the other")
    {
        std::swap(first, second);
    }
    w.showPanel(first);
    CHECK(show(w) == "# [a] #");
    w.showPanel(second);
    CHECK(show(w) == "# [a] ##");
}

TEST_CASE("workspace: the main window keeps a pane for files wherever panels go")
{
    Fixture f;
    Workspace& w = f.workspace;
    f.load("a");
    w.showPanel(PanelKind::Files);
    uint64_t panel = w.findPanel(PanelKind::Files)->number;
    w.moveTab(Side::Left); // the only file, into the panel's pane
    CHECK(show(w) == "[#a]");
    w.closeTab(w.activeTab()->number);
    CHECK(w.panes().size() == 2);
    CHECK(w.fileTab() == nullptr);
    f.load("a");
    CHECK(show(w) == "# [a]");
    w.moveTabToNewWindow(w.activeTab()->number);
    CHECK(show(w) == "#  | [a]");
    w.moveTabBeside(panel, w.focusedPane().number, Side::Right);
    CHECK(show(w) == " | a [#]");
    f.load("b"); // from the panel: in the main window
    CHECK(show(w) == "[b] | a #");
    w.moveTabBeside(w.activeTab()->number, w.windows()[1]->layout.panes()[0], Side::Up);
    CHECK(show(w) == " | [b] a #");
    w.moveTabBeside(panel, w.layout(w.mainWindow()).panes()[0], Side::Right); // beside the empty one
    CHECK(show(w) == " [#] | b a");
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
        switch (random() % 19)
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
        case 9:
            if (w.windows().size() < 5)
            {
                w.moveTabToNewWindow(w.focusedPane().active);
            }
            break;
        case 10: w.moveTabToNextWindow(); break;
        case 11: w.focusWindow(w.windows()[random() % w.windows().size()]->number); break;
        case 12:
            if (random() % 4 == 0)
            {
                w.closeWindow(w.windows()[random() % w.windows().size()]->number);
            }
            break;
        case 13: w.togglePanel(PanelKind::Files); break;
        case 14: w.focusPanel(PanelKind::Files); break;
        case 15: w.focusFiles(); break;
        case 18: w.togglePanel(random() % 2 == 0 ? PanelKind::Search : PanelKind::Problems); break;
        default:
        {
            const Pane& pane = *w.panes()[random() % w.panes().size()];
            if (!pane.tabs.empty())
            {
                w.closeTab(pane.tabs[random() % pane.tabs.size()]->number);
            }
        }
        }

        // The layouts and the panes agree; the main window has a pane for
        // files, and only that one may be empty; there's one panel at most;
        // and exactly the files with tabs are open.
        std::vector<uint64_t> placed;
        for (const auto& window : w.windows())
        {
            for (uint64_t pane : window->layout.panes())
            {
                placed.push_back(pane);
            }
        }
        REQUIRE(placed.size() == w.panes().size());
        std::vector<uint64_t> shown;
        std::vector<uint64_t> inMain = w.layout(w.mainWindow()).panes();
        int panels = 0;
        int forFiles = 0;
        for (const auto& pane : w.panes())
        {
            REQUIRE(std::ranges::contains(placed, pane->number));
            bool isMain = std::ranges::contains(inMain, pane->number);
            forFiles += isMain && !pane->hasOnlyPanels();
            REQUIRE((!pane->tabs.empty() || isMain));
            REQUIRE((pane->activeTab() != nullptr) == !pane->tabs.empty());
            REQUIRE(pane->recent.size() == pane->tabs.size());
            for (const auto& tab : pane->tabs)
            {
                REQUIRE(std::ranges::contains(pane->recent, tab->number));
                panels += tab->panel() != nullptr;
                if (tab->view())
                {
                    shown.push_back(tab->view()->file.number);
                }
            }
        }
        REQUIRE(panels <= 3);
        REQUIRE(forFiles >= 1);
        for (uint64_t pane : inMain)
        {
            REQUIRE((!w.findPane(pane)->tabs.empty() || forFiles == 1));
        }
        const Tab* fileTab = w.fileTab();
        REQUIRE((!fileTab || fileTab->view()));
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
