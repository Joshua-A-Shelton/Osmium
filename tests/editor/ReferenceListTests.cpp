#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "WorkspaceFixture.h"

#include "editor/ReferenceList.h"
#include "project/FileList.h"

#include <filesystem>
#include <fstream>
#include <string>

using namespace osmium;
using namespace osmium::editor;

namespace {

using Kind = LanguageServers::Reference::Kind;

struct ListFixture : testing::Fixture
{
    ReferenceList list{{.runInBackground = [this](FileSession::Job job) { jobs.push_back(std::move(job)); },
                        .changed = [] {}},
                       session};
    int shown = 0;

    ListFixture()
    {
        std::filesystem::create_directories(folder / "d");
        write("a", "one two\n  one\n\none one\n");
        write("b", "one\n");
        write("d/c", "x\nint one;\n");
    }
    void write(const char* name, std::string_view text) const
    {
        std::ofstream(file(name), std::ios::binary) << text;
    }
    LanguageServers::Reference place(const char* name, size_t line, size_t character, Kind kind = Kind::Use) const
    {
        return {file(name), {{line, character}, {line, character + 3}}, kind};
    }
    ReferenceList::Content content() const
    {
        return {.name = "one",
                .folder = folder,
                .references = {place("b", 0, 0), place("a", 3, 4), place("a", 0, 0, Kind::Declaration),
                               place("a", 1, 2), place("d/c", 1, 4, Kind::Definition), place("a", 3, 0)}};
    }
    void show(ReferenceList::Content what, bool isSame = false)
    {
        list.show(std::move(what), isSame, [this] { ++shown; });
        runAll();
    }
    // The rows, the selected one with a star: "a 0 1* c 0".
    std::string text()
    {
        list.update();
        runAll();
        std::string out;
        for (size_t i = 0; i < list.rowCount(); ++i)
        {
            ResultList::Row row = list.row(i);
            out += i == 0 ? "" : " ";
            out += row.line ? std::to_string(row.file->lines[*row.line].number) : std::string(list.nameOf(*row.file));
            out += i == list.selected() ? "*" : "";
        }
        return out;
    }
};

} // namespace

TEST_CASE("references: in the tree's order, with what's outside only counted")
{
    ListFixture f;
    CHECK(f.list.summary() == "No references");
    ReferenceList::Content content = f.content();
    content.references.push_back({std::filesystem::temp_directory_path() / "elsewhere", {}, Kind::Use});
    CHECK(ReferenceList::count(content).inside == 6);
    CHECK(ReferenceList::count(content).outside == 1);
    f.show(content);
    CHECK(f.shown == 1);
    CHECK(f.text() == "d/c* 1 a 0 1 3 b 0");
    CHECK(f.list.summary() == "one: 6 references in 3 files (1 outside the folder)");
    CHECK(f.list.wordFor(f.list.row(1)) == "definition");
    CHECK(f.list.wordFor(f.list.row(3)) == "declaration");
    CHECK(f.list.wordFor(f.list.row(4)) == "");
    CHECK(f.list.row(4).file->textOf(1) == "one");
    ReferenceList::Target target = f.list.target(f.list.row(4));
    CHECK(target.file == f.file("a"));
    CHECK(target.range == TextRange{10, 13});
    CHECK(target.text == "one");
    CHECK(target.line == 1);

    f.show({.name = "one", .folder = f.folder, .references = {f.place("b", 0, 0)}, .isCut = true});
    CHECK(f.text() == "b* 0");
    CHECK(f.list.summary() == "one: 1+ references in 1 file");
    f.show({.name = "one", .kind = ReferenceList::Kind::MacroDefinitions, .references = {f.place("b", 0, 0)}});
    CHECK(f.list.summary() == "one: 1 place in macro definitions");
    f.list.clear();
    CHECK(f.text() == "");
}

TEST_CASE("references: the rows move along with edits")
{
    ListFixture f;
    f.show(f.content());
    f.list.select(4);
    f.load("a");
    CHECK(f.text() == "d/c 1 a 0 1* 3 b 0");
    TextState& state = f.workspace.activeTab()->view()->state;
    state.setCursor(0, false);
    f.type("\n");
    CHECK(f.text() == "d/c 1 a 1 2* 4 b 0");
    // One that's replaced as a whole is still there.
    state.setSelection(1, 4);
    f.type("three");
    CHECK(f.text() == "d/c 1 a 1 2* 4 b 0");
    CHECK(f.list.target(f.list.row(3)).text == "three");
    // Deleted.
    state.setSelection(0, 8);
    f.type("z");
    CHECK(f.text() == "d/c 1 a 1* 3 b 0");
    // Its edits are given up: it's as on disk again.
    f.answers = {UnsavedChoice::Discard};
    f.workspace.closeTab(f.tab(0));
    CHECK(f.text() == "d/c 1 a 0 1* 3 b 0");
}

TEST_CASE("references: overriding functions, declared or defined")
{
    ListFixture f;
    f.write("a", "void one(int a = f({})) override;\nvoid one() override { }\n");
    f.show({.name = "one", .references = {f.place("a", 0, 5, Kind::Overriding), f.place("a", 1, 5, Kind::Overriding)}});
    CHECK(f.list.wordFor(f.list.row(1)) == "declaration");
    CHECK(f.list.wordFor(f.list.row(2)) == "definition");
}

TEST_CASE("references: an edit while the files are read")
{
    ListFixture f;
    f.load("a");
    f.list.show(f.content(), false, [] {});
    f.type("\n\n");
    f.runAll();
    CHECK(f.text() == "d/c* 1 a 2 3 5 b 0");
}

TEST_CASE("references: what was left out stays out when the rest comes")
{
    ListFixture f;
    ReferenceList::Content part = f.content();
    part.isPartial = true;
    std::erase_if(part.references, [&](const auto& each) { return each.file == f.file("d/c"); });
    f.show(part);
    CHECK(f.list.isPartial());
    CHECK(f.list.summary() == "one: 5 references in 2 files. Still indexing…");
    CHECK(f.text() == "a* 0 1 3 b 0");
    f.list.select(2);
    f.list.removeSelected();
    CHECK(f.text() == "a 0 3* b 0");
    f.list.select(3);
    f.list.removeSelected();
    CHECK(f.text() == "a 0 3*");
    CHECK(f.list.summary() == "one: 3 references in 1 file. Still indexing…");
    f.show(f.content(), true);
    CHECK_FALSE(f.list.isPartial());
    CHECK(f.text() == "d/c 1 a 0 3*");
    f.list.toggle(2);
    f.show(f.content(), true);
    CHECK(f.text() == "d/c 1 a*");
    f.show(f.content()); // another time
    CHECK(f.text() == "d/c* 1 a 0 1 3 b 0");
}

TEST_CASE("references: a closed file that's changed here")
{
    ListFixture f;
    f.show(f.content());
    f.write("a", "three two\n  three\n\nthree\n");
    f.list.changedOnDisk(f.file("a"), {{0, 3, 5}, {12, 3, 5}, {19, 3, 5}, {25, 3, 0}});
    CHECK(f.text() == "d/c* 1 a 0 1 3 b 0");
    CHECK(f.list.target(f.list.row(5)).text == "three");
    CHECK(f.list.summary() == "one: 5 references in 3 files");
}

TEST_CASE("file list: the tree's order of two paths")
{
    using project::isListedBefore;
    CHECK(isListedBefore("z/a", "a"));
    CHECK(isListedBefore("a/z/b", "a/c"));
    CHECK(isListedBefore("a/B", "a/c"));
    CHECK(isListedBefore("A", "a"));
    CHECK_FALSE(isListedBefore("a", "a"));
    CHECK_FALSE(isListedBefore("b/a", "a/b"));
}
