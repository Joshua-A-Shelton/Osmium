#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "WorkspaceFixture.h"

#include "editor/FolderReplace.h"
#include "editor/FolderSearch.h"

#include <filesystem>
#include <fstream>
#include <string>

using namespace osmium::editor;

namespace {

struct SearchFixture : osmium::editor::testing::Fixture
{
    bool answer = true;
    std::string question;
    FolderSearch search;
    FolderReplace replace;

    SearchFixture()
        : search(
              {
                  .runInBackground = [this](FolderSearch::Job job) { jobs.push_back(std::move(job)); },
                  .changed = [] {},
                  .userIgnoreFile = {},
                  .workers = 3,
              },
              session),
          replace(
              {
                  .ask =
                      [this](const std::string& text) {
                          question = text;
                          return answer;
                      },
                  .done =
                      [this] {
                          search.listAgain();
                          search.start();
                      },
              },
              session)
    {
        std::filesystem::create_directories(folder / "d");
        write("a", "one\ntwo one\n");
        write("b", "two\n");
        write("c", "One one\n");
        write("d/e", "x\n  one\n");
        search.setFolder(folder);
    }
    void write(const char* name, std::string_view text) const
    {
        std::ofstream(file(name), std::ios::binary) << text;
    }
    void find(const char* text)
    {
        search.setQuery({.text = text});
        CHECK(search.startsAt().has_value());
        search.startDue();
        runAll();
        CHECK(search.isReady());
    }
    // The rows, the selected one with a star: "a 0 1* c 0".
    std::string show() const
    {
        std::string out;
        for (size_t i = 0; i < search.rowCount(); ++i)
        {
            FolderSearch::Row row = search.row(i);
            out += i == 0 ? "" : " ";
            out += row.line ? std::to_string(row.file->lines[*row.line].number)
                            : std::string((*search.results().files)[row.file->index]);
            out += i == search.selected() ? "*" : "";
        }
        return out;
    }
};

} // namespace

TEST_CASE("folder search: finds in all files, in the tree's order")
{
    SearchFixture f;
    f.find("one");
    CHECK(f.show() == "d/e* 1 a 0 1 c 0");
    CHECK(f.search.results().matchCount == 5);
    CHECK(f.search.results().pathOf(*f.search.row(0).file) == f.folder / "d" / "e");
    CHECK(!f.search.results().isCut);
    f.find("nothing like it");
    CHECK(f.show() == "");
    f.search.moveSelection(1); // with nothing there
    CHECK(!f.search.selectNextLine(true));
    f.search.removeSelected();
    f.search.setQuery({});
    CHECK(f.search.isReady());
    CHECK(f.jobs.empty());
}

TEST_CASE("folder search: a new search stops the one before, whose results stay until then")
{
    SearchFixture f;
    f.find("one");
    f.search.setQuery({.text = "tw"});
    f.search.startDue();
    f.search.setQuery({.text = "two"});
    CHECK(!f.search.isReady());
    CHECK(f.show() == "d/e* 1 a 0 1 c 0");
    f.runAll(); // the first one's jobs, which find nothing any more
    CHECK(f.show() == "d/e* 1 a 0 1 c 0");
    f.search.startDue();
    f.runAll();
    CHECK(f.show() == "a* 1 b 0");
    CHECK(f.search.results().query.text == "two");

    // New files are found once the files are listed again.
    f.write("aa", "two");
    f.search.start();
    f.runAll();
    CHECK(f.show() == "a* 1 b 0");
    f.search.listAgain();
    f.search.start();
    f.runAll();
    CHECK(f.show() == "a* 1 aa 0 b 0");
}

TEST_CASE("folder search: open files as they are in the editor")
{
    SearchFixture f;
    f.load("b");
    f.type("one\none\n");
    f.find("one");
    CHECK(f.show() == "d/e* 1 a 0 1 b 0 1 c 0");
    f.search.select(9);
    CHECK(f.show() == "d/e 1 a 0 1 b 0 1 c 0*");
    f.type("one\n");
    f.search.update();
    f.runAll();
    CHECK(f.show() == "d/e 1 a 0 1 b 0 1 2 c 0*"); // still on that one
    f.workspace.activeTab()->view()->state.selectAll();
    f.type("x");
    f.search.update();
    f.runAll();
    CHECK(f.show() == "d/e 1 a 0 1 c 0*");
    // Its edits are given up: it's as on disk again.
    f.write("b", "one");
    f.answers = {UnsavedChoice::Discard};
    f.workspace.closeTab(f.tab(0));
    f.search.update();
    f.runAll();
    CHECK(f.show() == "d/e 1 a 0 1 b 0 c 0*");
}

TEST_CASE("folder search: going through the rows")
{
    SearchFixture f;
    f.find("one");
    CHECK(f.search.selectNextLine(true));
    CHECK(f.show() == "d/e 1* a 0 1 c 0");
    f.search.selectNextLine(true);
    CHECK(f.show() == "d/e 1 a 0* 1 c 0");
    f.search.selectNextLine(false);
    f.search.selectNextLine(false);
    CHECK(f.show() == "d/e 1 a 0 1 c 0*");
    f.search.select(3);
    f.search.toggle(3); // hides the lines of the file it's in
    CHECK(f.show() == "d/e 1 a* c 0");
    f.search.toggle(2);
    CHECK(f.show() == "d/e 1 a 0* 1 c 0");
    f.search.removeSelected();
    CHECK(f.show() == "d/e 1 a 1* c 0");
    CHECK(f.search.results().matchCount == 4);
    f.search.select(0);
    f.search.removeSelected();
    CHECK(f.show() == "a* 1 c 0");
}

TEST_CASE("folder replace: on disk, in the editor, and back")
{
    SearchFixture f;
    f.load("a");
    f.find("one");
    f.answer = false;
    f.replace.replaceAll(f.search.results(), "three");
    CHECK(f.question == "Replace 5 matches of 'one' in 3 files with 'three'?");
    CHECK(f.jobs.empty());

    f.answer = true;
    f.search.select(1);
    f.search.removeSelected(); // not in d/e
    f.replace.replaceAll(f.search.results(), "three");
    CHECK(f.replace.isRunning());
    f.runAll();
    CHECK(!f.replace.isRunning());
    CHECK(f.session.message()->text == "Replaced 4 in 2 files");
    CHECK(f.text() == "three\ntwo three\n");
    CHECK(f.buffer().modified());
    CHECK(f.onDisk("a") == "one\ntwo one\n");
    CHECK(f.onDisk("c") == "three three\n");
    CHECK(f.onDisk("d/e") == "x\n  one\n");
    CHECK(f.show() == "d/e* 1"); // it has searched again

    REQUIRE(f.replace.canUndo());
    f.replace.undo();
    f.runAll();
    CHECK(f.text() == "one\ntwo one\n");
    CHECK(!f.buffer().modified());
    CHECK(f.onDisk("c") == "One one\n");
    CHECK(!f.replace.canUndo());
}

TEST_CASE("folder replace: files that were changed since are left alone")
{
    SearchFixture f;
    f.find("one");
    f.write("c", "- one\n");
    f.replace.replaceAll(f.search.results(), "");
    CHECK(f.question.ends_with("with nothing?"));
    f.runAll();
    CHECK(f.session.message()->text == "Replaced 3 in 2 files. 1 file was left alone, changed meanwhile");
    CHECK(f.onDisk("c") == "- one\n");
    CHECK(f.onDisk("a") == "\ntwo \n");

    // Before undo, one is opened and edited, and another opened only.
    f.workspace.files().open(f.file("a"));
    f.runAll();
    f.type("mine");
    f.workspace.files().open(f.file("d/e"));
    f.runAll();
    f.replace.undo();
    f.runAll();
    CHECK(f.session.message()->text == "Took back the replacement in 1 file. 1 file was left alone, changed meanwhile");
    CHECK(f.onDisk("a") == "\ntwo \n");
    CHECK(f.onDisk("d/e") == "x\n  one\n");
    CHECK(f.text() == "x\n  one\n"); // read again
}

TEST_CASE("folder replace: more files than one job does")
{
    SearchFixture f;
    for (int i = 0; i < 100; ++i)
    {
        f.write(("d/" + std::to_string(i)).c_str(), "one");
    }
    f.search.listAgain();
    f.find("one");
    f.replace.replaceAll(f.search.results(), "two");
    f.runAll();
    CHECK(f.session.message()->text == "Replaced 105 in 103 files");
    CHECK(f.show() == "");
    f.replace.undo();
    f.runAll();
    CHECK(f.search.results().matchCount == 105);
}
