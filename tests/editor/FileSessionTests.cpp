// Opening, saving, closing and quitting, with one pane. (WorkspaceTests.cpp
// has several.)

#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "WorkspaceFixture.h"

#include <chrono>
#include <filesystem>
#include <functional>
#include <fstream>
#include <string>
#include <vector>

using namespace osmium::editor;
using osmium::editor::testing::Fixture;

TEST_CASE("session: open, edit and save")
{
    Fixture f;
    CHECK(f.workspace.activeTab() == nullptr);
    f.load("a");
    CHECK(f.activeChanges == 1);
    CHECK(f.text() == "A");
    f.type("1");
    f.save();
    CHECK(f.buffer().modified()); // not until it's written
    f.runAll();
    CHECK(!f.buffer().modified());
    CHECK(f.onDisk("a") == "1A");
    CHECK(f.saved == "a");
}

TEST_CASE("session: a file that can't be opened changes nothing")
{
    Fixture f;
    f.load("a");
    f.session.open(f.file("missing"));
    f.runAll();
    CHECK(f.tabs() == "a");
    CHECK(f.text() == "A");
    REQUIRE(f.session.message());
    CHECK(f.session.message()->isError);
}

TEST_CASE("session: each file opens in its own tab, once")
{
    Fixture f;
    uint64_t a = f.load("a");
    f.type("1");
    f.load("b");
    CHECK(f.tabs() == "ab");
    CHECK(f.text() == "B");
    CHECK(f.asked == 0); // nothing went away
    f.load("a"); // open already
    CHECK(f.tabs() == "ab");
    CHECK(f.workspace.activeTab()->number == a);
    CHECK(f.text() == "1A"); // with its unsaved change
    // By another name for the same file.
    f.load("b");
    f.session.open(f.folder / "." / "a");
    CHECK(f.jobs.empty());
    CHECK(f.workspace.activeTab()->number == a);
}

TEST_CASE("session: of several files loading, the last asked for is active")
{
    Fixture f;
    f.session.open(f.file("a"));
    f.session.open(f.file("b"));
    f.session.open(f.file("b")); // twice, before it has loaded
    std::swap(f.jobs[0], f.jobs[2]); // and they finish out of order
    f.runAll();
    CHECK(f.tabs() == "ba");
    CHECK(f.text() == "B");
}

TEST_CASE("session: going through recent files")
{
    Fixture f;
    f.load("abc");
    // One press goes to the previous file, and another back again.
    f.workspace.switchRecent(true);
    f.workspace.finishSwitch();
    CHECK(f.text() == "B");
    f.workspace.switchRecent(true);
    f.workspace.finishSwitch();
    CHECK(f.text() == "C");
    // Pressed again before finishing: further back, then round to the start.
    f.workspace.switchRecent(true);
    f.workspace.switchRecent(true);
    CHECK(f.text() == "A");
    f.workspace.switchRecent(true);
    CHECK(f.text() == "C");
    f.workspace.switchRecent(false);
    CHECK(f.text() == "A");
    f.workspace.finishSwitch(); // now a, c, b
    f.workspace.switchRecent(true);
    CHECK(f.text() == "C");
}

TEST_CASE("session: closing goes back to the most recently active file")
{
    Fixture f;
    f.load("abc");
    f.workspace.activate(f.tab(0));
    f.workspace.closeTab(f.workspace.activeTab()->number);
    CHECK(f.tabs() == "bc");
    CHECK(f.text() == "C");
    f.workspace.closeTab(f.tab(0)); // not the active one
    CHECK(f.tabs() == "c");
    CHECK(f.text() == "C");
    f.workspace.closeTab(f.workspace.activeTab()->number);
    CHECK(f.tabs() == "");
    CHECK(f.text() == "none");
    CHECK(f.asked == 0);
    f.workspace.closeTab(99); // no such file
    f.session.save(99);    // nothing to save
    CHECK(f.jobs.empty());
}

TEST_CASE("session: closing a changed file asks")
{
    Fixture f;
    f.load("ab");
    uint64_t a = f.tab(0);
    f.workspace.activate(a);
    f.type("1");
    f.workspace.activate(f.tab(1));
    SUBCASE("save")
    {
        f.answers = {UnsavedChoice::Save};
        f.workspace.closeTab(a);
        CHECK(f.workspace.activeTab()->number == a); // shown, for the question
        CHECK(f.tabs() == "ab");              // until it's saved
        f.runAll();
        CHECK(f.tabs() == "b");
        CHECK(f.onDisk("a") == "1A");
    }
    SUBCASE("discard")
    {
        f.answers = {UnsavedChoice::Discard};
        f.workspace.closeTab(a);
        CHECK(f.tabs() == "b");
        CHECK(f.onDisk("a") == "A");
    }
    SUBCASE("cancel")
    {
        f.answers = {UnsavedChoice::Cancel};
        f.workspace.closeTab(a);
        CHECK(f.tabs() == "ab");
        CHECK(f.text() == "1A");
    }
    CHECK(f.asked == 1);
}

TEST_CASE("session: a save writes its own file's text, as it was when asked for")
{
    Fixture f;
    f.load("a");
    f.type("1");
    f.save();
    f.type("2");
    f.save(); // waits for the first
    f.type("3");
    f.load("b"); // runs everything
    CHECK(f.text() == "B");
    CHECK(f.onDisk("a") == "12A");
    CHECK(f.onDisk("b") == "B");
    CHECK(f.session.files()[0]->buffer.modified()); // the 3 isn't saved
}

TEST_CASE("session: closing waits for a running save, and asks about later edits")
{
    Fixture f;
    uint64_t a = f.load("a");
    f.type("1");
    f.save();
    f.workspace.closeTab(a);
    f.workspace.closeTab(a); // again: no second question
    CHECK(f.tabs() == "a");
    SUBCASE("no more edits: no question")
    {
        f.runAll();
        CHECK(f.tabs() == "");
        CHECK(f.asked == 0);
    }
    SUBCASE("edited while saving")
    {
        f.type("2");
        f.answers = {UnsavedChoice::Cancel};
        f.runAll();
        CHECK(f.tabs() == "a");
        CHECK(f.text() == "12A");
        CHECK(f.asked == 1);
    }
}

TEST_CASE("session: closing two files at once closes both")
{
    Fixture f;
    f.load("abc");
    for (int i : {0, 1})
    {
        f.workspace.activate(f.tab(i));
        f.type("1");
    }
    f.answers = {UnsavedChoice::Save, UnsavedChoice::Save};
    f.workspace.closeTab(f.tab(0));
    f.workspace.closeTab(f.tab(1));
    f.runAll();
    CHECK(f.tabs() == "c");
    CHECK(f.onDisk("a") == "1A");
    CHECK(f.onDisk("b") == "1B");
}

TEST_CASE("session: quitting asks about each changed file")
{
    Fixture f;
    bool quit = false;
    auto quitting = [&] { f.session.whenAllHandled([&] { quit = true; }); };
    f.load("abc");
    for (int i : {0, 2}) // b stays unchanged
    {
        f.workspace.activate(f.tab(i));
        f.type("1");
    }
    SUBCASE("save one, discard the other")
    {
        f.answers = {UnsavedChoice::Save, UnsavedChoice::Discard};
        quitting();
        CHECK(!quit); // still saving
        f.runAll();
        CHECK(quit);
        CHECK(f.asked == 2); // the discarded one isn't asked about again
        CHECK(f.onDisk("a") == "1A");
        CHECK(f.onDisk("c") == "C");
    }
    SUBCASE("cancel at the second")
    {
        f.answers = {UnsavedChoice::Discard, UnsavedChoice::Cancel};
        quitting();
        f.runAll();
        CHECK(!quit);
        CHECK(f.tabs() == "abc"); // nothing lost, the discarded one included
        CHECK(f.session.files()[0]->buffer.modified());
        CHECK(f.text() == "1C"); // the file the question was about
    }
    SUBCASE("edited after answering")
    {
        f.answers = {UnsavedChoice::Save, UnsavedChoice::Discard, UnsavedChoice::Save};
        quitting();
        f.type("2"); // in c, just discarded, while a is being saved
        f.runAll();
        CHECK(quit);
        CHECK(f.asked == 3);
        CHECK(f.onDisk("c") == "12C");
    }
}

TEST_CASE("session: a failed save stops the close and the quit, and keeps the changes")
{
    Fixture f;
    bool quit = false;
    uint64_t a = f.load("a");
    f.type("1");
    // A folder in the file's place can't be written, whoever runs the test.
    std::filesystem::remove(f.file("a"));
    std::filesystem::create_directory(f.file("a"));
    f.answers = {UnsavedChoice::Save};
    SUBCASE("quit")
    {
        f.session.whenAllHandled([&] { quit = true; });
    }
    SUBCASE("close")
    {
        f.workspace.closeTab(a);
    }
    f.runAll();
    CHECK(!quit);
    CHECK(f.saved == "");
    CHECK(f.text() == "1A");
    CHECK(f.buffer().modified());
    REQUIRE(f.session.message());
    CHECK(f.session.message()->isError);
}

TEST_CASE("session: Save As moves the file to its new path")
{
    Fixture f;
    f.load("a");
    uint64_t fileA = f.workspace.activeTab()->view()->file.number;
    f.type("1");
    f.session.saveAs(fileA, f.file("new"));
    f.type("2");
    f.save(); // before the Save As is done: to the new path too
    f.session.open(f.file("new")); // open already, in effect
    f.runAll();
    CHECK(f.tabs() == "new");
    CHECK(!f.buffer().modified());
    CHECK(f.onDisk("new") == "12A");
    CHECK(f.onDisk("a") == "A");
}

TEST_CASE("session: Save As for a file in the background, a closed one, or a taken path")
{
    Fixture f;
    f.load("a");
    uint64_t fileA = f.workspace.activeTab()->view()->file.number;
    f.type("1");
    uint64_t b = f.load("b");
    uint64_t fileB = f.workspace.activeTab()->view()->file.number;
    f.session.saveAs(fileA, f.file("new")); // chosen before switching to b
    f.runAll();
    CHECK(f.onDisk("new") == "1A");
    CHECK(f.text() == "B");

    f.session.saveAs(fileA, f.file("b"));
    CHECK(f.jobs.empty());
    CHECK(f.session.message()->isError);
    CHECK(f.onDisk("b") == "B");

    f.workspace.closeTab(b);
    f.session.saveAs(fileB, f.file("other"));
    CHECK(f.jobs.empty());
    CHECK(f.session.message()->isError);
}

TEST_CASE("session: files with the same name are told apart by their folder")
{
    std::vector<std::filesystem::path> paths = {"/x/app/main.cpp", "/x/tool/main.cpp", "/x/app/other.h"};
    std::vector<std::string> expected = {"main.cpp (app)", "main.cpp (tool)", "other.h"};
    CHECK(shortNames(paths) == expected);
}

TEST_CASE("session: another tab width reaches open files, and one that's still loading")
{
    Fixture f;
    std::ofstream(f.file("a"), std::ios::binary) << "\tx";
    std::ofstream(f.file("b"), std::ios::binary) << "\tx";
    f.session.open(f.file("a"));
    f.runAll();
    f.session.open(f.file("b"));
    f.session.setTabWidth(8);
    CHECK(f.buffer().widestLine() == 9);
    f.runAll();
    CHECK(f.text() == "\tx");
    CHECK(f.tabs() == "ab");
    CHECK(f.buffer().tabWidth() == 8);
    CHECK(f.buffer().widestLine() == 9);
}

namespace {

// Another program writes a file, and the watcher reports its folder.
void writeOutside(Fixture& f, const char* name, const char* text)
{
    std::ofstream(f.file(name), std::ios::binary) << text;
    // Two writes may come within one tick of the file system's clock.
    static int seconds = 0;
    std::filesystem::last_write_time(f.file(name),
                                     std::filesystem::file_time_type::clock::now() + std::chrono::seconds(++seconds));
}
void report(Fixture& f)
{
    f.session.foldersChanged({&f.folder, 1});
    f.runAll();
}

} // namespace

TEST_CASE("session: a file changed by another program is taken over, if it has no edits")
{
    Fixture f;
    writeOutside(f, "a", "1\n2\n3\n4\n5\n");
    f.load("a");
    TextState& state = f.workspace.activeTab()->view()->state;
    state.setCursor(6, false); // in front of the 4
    state.scroll.line = 3;
    writeOutside(f, "a", "0\n1\n2\n3\n4\nfive\n");
    report(f);
    CHECK(f.text() == "0\n1\n2\n3\n4\nfive\n");
    CHECK(!f.buffer().modified());
    CHECK(!f.session.message());
    CHECK(state.primaryCursor().head == 8); // still there
    CHECK(state.scroll.line == 4);
    // Taken back, it's an unsaved change; and saved, it's not asked about.
    CHECK(state.undo());
    CHECK(f.text() == "1\n2\n3\n4\n5\n");
    CHECK(state.primaryCursor().head == 6);
    CHECK(f.buffer().modified());
    f.save();
    f.runAll();
    CHECK(f.onDisk("a") == "1\n2\n3\n4\n5\n");
    CHECK(f.askedOverwrite == 0);
    // Our own save is reported too.
    report(f);
    CHECK(!f.buffer().modified());
    CHECK(state.redo());
    CHECK(f.text() == "0\n1\n2\n3\n4\nfive\n");
}

TEST_CASE("session: a file changed by another program is left alone, if it has edits")
{
    Fixture f;
    f.load("a");
    f.type("1");
    writeOutside(f, "a", "other");
    SUBCASE("noticed at once")
    {
        report(f);
        REQUIRE(f.session.message());
        CHECK(f.session.message()->text.contains("changed by another program"));
        f.session.clearMessage();
        report(f);
        CHECK(!f.session.message()); // said once
    }
    SUBCASE("noticed only when it's saved")
    {
    }
    CHECK(f.text() == "1A");
    f.save();
    f.runAll();
    CHECK(f.askedOverwrite == 1);
    CHECK(f.onDisk("a") == "other");
    CHECK(f.buffer().modified());
    // Without the edits it still isn't what's on disk.
    f.workspace.activeTab()->view()->state.undo();
    CHECK(f.buffer().modified());
    f.workspace.activeTab()->view()->state.redo();
    f.overwrite = true;
    f.save();
    f.runAll();
    CHECK(f.askedOverwrite == 2);
    CHECK(f.onDisk("a") == "1A");
    CHECK(!f.buffer().modified());
    f.type("2");
    f.save();
    f.runAll();
    CHECK(f.askedOverwrite == 2);
    CHECK(f.onDisk("a") == "12A");
}

TEST_CASE("session: the same text written again is no change")
{
    Fixture f;
    f.load("a");
    f.type("1");
    writeOutside(f, "a", "A");
    report(f);
    CHECK(!f.session.message());
    // Changed, and changed back.
    writeOutside(f, "a", "B");
    report(f);
    writeOutside(f, "a", "A");
    report(f);
    f.workspace.activeTab()->view()->state.undo();
    CHECK(!f.buffer().modified());
    f.type("1");
    f.save();
    f.runAll();
    CHECK(f.askedOverwrite == 0);
    CHECK(f.onDisk("a") == "1A");
}

TEST_CASE("session: a deleted file stays open, unsaved")
{
    Fixture f;
    f.load("a");
    std::filesystem::remove(f.file("a"));
    report(f);
    CHECK(f.text() == "A");
    CHECK(f.buffer().modified());
    REQUIRE(f.session.message());
    CHECK(f.session.message()->text.contains("deleted"));
    SUBCASE("saved")
    {
        f.save();
        f.runAll();
        CHECK(f.onDisk("a") == "A");
        CHECK(!f.buffer().modified());
        CHECK(f.askedOverwrite == 0);
    }
    SUBCASE("back, with another text")
    {
        writeOutside(f, "a", "new");
        f.session.foldersChanged({}); // its folder may be new, and not known yet
        f.runAll();
        CHECK(f.text() == "new");
        CHECK(!f.buffer().modified());
    }
    SUBCASE("closed")
    {
        f.answers = {UnsavedChoice::Cancel};
        f.workspace.closeTab(f.workspace.activeTab()->number);
        CHECK(f.asked == 1);
        CHECK(f.tabs() == "a");
    }
}

TEST_CASE("session: closing or quitting doesn't overwrite another program's change unasked")
{
    Fixture f;
    f.load("a");
    f.type("1");
    writeOutside(f, "a", "other");
    f.answers = {UnsavedChoice::Save};
    bool quit = false;
    f.session.whenAllHandled([&] { quit = true; });
    SUBCASE("no")
    {
        f.runAll();
        CHECK(!quit);
        CHECK(f.onDisk("a") == "other");
    }
    SUBCASE("yes")
    {
        f.overwrite = true;
        f.runAll();
        CHECK(quit);
        CHECK(f.onDisk("a") == "1A");
    }
    CHECK(f.askedOverwrite == 1);
}

TEST_CASE("session: a file changes on disk while it's being looked at, or saved")
{
    Fixture f;
    f.load("a");
    SUBCASE("changed again")
    {
        writeOutside(f, "a", "B");
        f.session.foldersChanged({&f.folder, 1});
        std::function<void()> finish = f.jobs.front()();
        f.jobs.pop_front();
        writeOutside(f, "a", "C");
        f.session.foldersChanged({&f.folder, 1});
        CHECK(f.jobs.empty()); // one at a time
        finish();
        CHECK(f.text() == "B");
        f.runAll();
        CHECK(f.text() == "C");
    }
    SUBCASE("saved meanwhile")
    {
        writeOutside(f, "a", "B");
        f.session.foldersChanged({&f.folder, 1});
        f.type("1");
        f.overwrite = true;
        f.save();
        f.runAll();
        CHECK(f.onDisk("a") == "1A");
        CHECK(f.text() == "1A");
        CHECK(!f.buffer().modified());
    }
    SUBCASE("edited meanwhile")
    {
        writeOutside(f, "a", "B");
        f.session.foldersChanged({&f.folder, 1});
        std::function<void()> finish = f.jobs.front()();
        f.jobs.pop_front();
        f.type("1");
        finish();
        CHECK(f.text() == "1A");
    }
    SUBCASE("without edits, saving takes over what's there")
    {
        writeOutside(f, "a", "B");
        f.save();
        f.runAll();
        CHECK(f.askedOverwrite == 0);
        CHECK(f.onDisk("a") == "B");
        CHECK(f.text() == "B");
    }
    SUBCASE("closed meanwhile")
    {
        writeOutside(f, "a", "B");
        f.session.foldersChanged({&f.folder, 1});
        f.workspace.closeTab(f.workspace.activeTab()->number);
        f.runAll();
        CHECK(f.tabs().empty());
    }
}

TEST_CASE("session: a reload keeps cursors in rewritten lines, and finds other line endings")
{
    Fixture f;
    writeOutside(f, "a", "one\ntwo\nthree\n");
    f.load("a");
    TextState& state = f.workspace.activeTab()->view()->state;
    state.setCursor(10, false); // th|ree
    writeOutside(f, "a", "one\r\ntwo\r\nthree\r\n");
    report(f);
    CHECK(f.buffer().lineEnding() == LineEnding::Crlf);
    CHECK(state.primaryCursor().head == 12);
    state.undo();
    CHECK(f.buffer().lineEnding() == LineEnding::Lf);
    CHECK(state.primaryCursor().head == 10);
    state.redo();
    writeOutside(f, "a", "x"); // much shorter
    report(f);
    CHECK(state.primaryCursor().head == 1);
}

#if !defined(_WIN32) // links need special rights there
TEST_CASE("session: a file that's opened by a link")
{
    Fixture f;
    std::filesystem::create_directories(f.folder / "links");
    std::filesystem::create_symlink(f.file("a"), f.folder / "links" / "l");
    f.session.open(f.folder / "links" / "l");
    f.runAll();
    CHECK(f.session.foldersToWatch() ==
          std::vector{f.folder / "links", std::filesystem::canonical(f.folder)});
    writeOutside(f, "a", "new");
    report(f);
    CHECK(f.text() == "new");
}
#endif

TEST_CASE("session: open files follow when they or their folder are renamed")
{
    Fixture f;
    std::filesystem::create_directory(f.file("in"));
    std::ofstream(f.folder / "in" / "x", std::ios::binary) << "X";
    f.session.open(f.folder / "in" / "x");
    f.runAll();
    f.type("1");
    auto rename = [&] {
        return [&]() -> std::function<void()> {
            CHECK(osmium::renamePath(f.file("in"), f.file("out")));
            return [&] { f.session.renamed(f.file("in"), f.file("out")); };
        };
    };
    SUBCASE("with a save before, and one during it")
    {
        f.save();
        f.session.changeOnDisk(rename());
        CHECK(f.jobs.size() == 1); // it waits
        f.runJob();
        REQUIRE(f.jobs.size() == 1);
        f.type("2");
        f.save();
        CHECK(f.jobs.size() == 1); // now the save does
        f.runAll();
        CHECK(!std::filesystem::exists(f.file("in")));
        CHECK(f.onDisk("out/x") == "12X");
    }
    SUBCASE("while it's being looked at")
    {
        std::vector<std::filesystem::path> folders = {f.folder / "in"};
        f.session.foldersChanged(folders);
        f.session.changeOnDisk(rename());
        std::swap(f.jobs[0], f.jobs[1]); // it won't be there
        f.runAll();
        CHECK(!f.session.message());
        CHECK(f.buffer().hasEdits());
        f.save();
        f.runAll();
        CHECK(f.onDisk("out/x") == "1X");
    }
    CHECK(f.buffer().path() == f.folder / "out" / "x");
    CHECK(!f.buffer().modified());
    CHECK(f.askedOverwrite == 0);
}

TEST_CASE("session: files that are deleted here are closed, unless they have edits")
{
    Fixture f;
    f.load("ab");
    f.type("1");
    f.load("c");
    f.workspace.split(Side::Right); // another tab on c
    f.session.changeOnDisk([&]() -> std::function<void()> {
        CHECK(osmium::deletePath(f.folder));
        return [&] { f.workspace.closeDeleted(f.folder); };
    });
    f.runAll();
    CHECK(f.tabs() == "b");
    CHECK(f.workspace.panes().size() == 1);
    CHECK(f.buffer().modified());
    CHECK(f.session.files().size() == 1);
}

TEST_CASE("session: a file keeps its encoding")
{
    using namespace std::string_view_literals;
    using osmium::buffer::Encoding;
    Fixture f;
    auto write = [&](std::string_view bytes) { std::ofstream(f.file("a"), std::ios::binary) << bytes; };
    write("\xFF\xFEh\0\r\0\n\0"sv);
    f.load("a");
    CHECK(f.text() == "h\r\n");
    CHECK(f.buffer().encoding() == Encoding::Utf16Le);
    CHECK(f.buffer().lineEnding() == LineEnding::Crlf);
    CHECK(!f.buffer().modified());
    f.type("\xE2\x86\x92");
    f.save();
    f.runAll();
    CHECK(f.onDisk("a") == "\xFF\xFE\x92\x21h\0\r\0\n\0"sv);
    CHECK(!f.buffer().modified());

    // Another encoding is a change like any other, until it's saved.
    uint64_t number = f.workspace.activeTab()->view()->file.number;
    f.session.changeEncoding(number, Encoding::Utf8Bom);
    f.runAll();
    CHECK(f.buffer().modified());
    f.session.changeEncoding(number, Encoding::Utf16Le);
    f.runAll();
    CHECK(!f.buffer().modified());
    f.session.changeEncoding(number, Encoding::Utf8Bom);
    f.runAll();
    f.save();
    f.runAll();
    CHECK(f.onDisk("a") == "\xEF\xBB\xBF\xE2\x86\x92h\r\n");
    CHECK(!f.buffer().modified());
    CHECK(f.askedOverwrite == 0);

    // Another program writes the same text in another encoding, and longer.
    write("\xE2\x86\x92h\r\n");
    std::filesystem::path folders[] = {f.folder};
    f.session.foldersChanged(folders);
    f.runAll();
    CHECK(f.buffer().encoding() == Encoding::Utf8);
    CHECK(!f.buffer().modified());

    // With damaged text in it, it can't be changed.
    write("\xFF\xFE\x00\xD8"sv);
    f.session.foldersChanged(folders);
    f.runAll();
    CHECK(f.buffer().encoding() == Encoding::Utf16Le);
    f.session.changeEncoding(number, Encoding::Utf8);
    f.runAll();
    CHECK(f.buffer().encoding() == Encoding::Utf16Le);
    REQUIRE(f.session.message());
    CHECK(f.session.message()->isError);
}

TEST_CASE("session: a file that has loaded doesn't take away another message")
{
    Fixture f;
    f.session.open(f.file("a"));
    f.runAll();
    CHECK(!f.session.message()); // it was "Loading"
    f.session.open(f.file("b"));
    f.session.showMessage("Something's wrong", true);
    f.runAll();
    REQUIRE(f.session.message());
    CHECK(f.session.message()->text == "Something's wrong");
}

TEST_CASE("session: read-only files")
{
    Fixture f;
    using OpenAs = FileSession::OpenAs;
    f.session.open(f.file("a"), {}, OpenAs::ReadOnly);
    f.runAll();
    CHECK(f.buffer().isReadOnly());
    uint64_t number = f.workspace.activeTab()->view()->file.number;
    f.session.save(number);
    CHECK(f.jobs.empty());
    REQUIRE(f.session.message());
    CHECK(f.session.message()->text == "This file is read-only");
    osmium::buffer::Encoding before = f.buffer().encoding();
    f.session.changeEncoding(number, osmium::buffer::Encoding::Utf16Le);
    CHECK(f.buffer().encoding() == before);

    // Going to a place in it keeps it so; opening it as usual doesn't.
    f.session.open(f.file("a"), {}, OpenAs::AsItIs);
    CHECK(f.buffer().isReadOnly());
    f.session.open(f.file("a"));
    CHECK_FALSE(f.buffer().isReadOnly());
    f.session.open(f.file("a"), {}, OpenAs::ReadOnly); // it's being edited
    CHECK_FALSE(f.buffer().isReadOnly());

    // A copy of one is the user's own.
    f.session.open(f.file("b"), {}, OpenAs::ReadOnly);
    f.runAll();
    f.session.saveAs(f.workspace.activeTab()->view()->file.number, f.file("copy"));
    f.runAll();
    CHECK(f.onDisk("copy") == "B");
    CHECK_FALSE(f.buffer().isReadOnly());
}
