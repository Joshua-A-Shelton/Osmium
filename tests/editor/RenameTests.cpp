// Renaming, with the server of TestProgram.cpp: it knows every whole word of
// the open files, in comments too, and "local" at a file's start makes all
// names local. The files' language is C++ but for its name.

#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "ServersFixture.h"
#include "editor/NameSearch.h"
#include "editor/Rename.h"

#include <algorithm>
#include <optional>
#include <string>

using namespace osmium;
using namespace osmium::editor;

namespace {

// C++ for these files, with this server.
void writeLanguage(const std::filesystem::path& folder, const std::string& server)
{
    std::string cpp(std::ranges::find(builtInLanguages, "cpp", &BuiltInLanguage::name)->file);
    Json parsed = Json::parse(cpp).value();
    Json::Object language;
    for (const auto& [key, value] : *parsed.object())
    {
        if (key != "files" && key != "server")
        {
            language.emplace_back(key, value);
        }
    }
    language.emplace_back("files", Json(Json::Array{Json("a"), Json("b"), Json("c")}));
    language.emplace_back("server", Json::parse(server).value());
    std::ofstream(folder / "toy.json") << Json(std::move(language)).write(false);
}

struct Setup
{
    testing::ServersFixture s;
    std::vector<std::string> questions;
    bool answer = true;
    bool usuallyInComments = false;
    int done = 0;
    std::vector<Notice> notices;
    std::optional<ReferenceList::Content> shown;
    std::string changedOnDisk;
    ReferenceList references{
        {.runInBackground = [this](NameSearch::Job job) { s.f.jobs.push_back(std::move(job)); }, .changed = [] {}},
        s.f.session};
    Rename rename{
        {
            .ask =
                [this](const std::string& question) {
                    questions.push_back(question);
                    return answer;
                },
            .usuallyInComments = [this] { return usuallyInComments; },
            .changed = [] {},
            .done = [this] { ++done; },
            .notify = [this](Notice notice) { notices.push_back(std::move(notice)); },
            .withdraw = [this](const std::string&) { notices.clear(); },
            .showPlaces = [this](ReferenceList::Content content) { shown = std::move(content); },
            .renames =
                [this](const std::string& from, const std::string& to,
                       const std::vector<ReferenceList::Places>& places) { references.rename(from, to, places); },
            .undoes = [this] { references.undoRename(); },
            .changedOnDisk = [this](const std::filesystem::path& file,
                                    const std::vector<ReplacedText>&) { changedOnDisk += file.filename().string(); },
        },
        {.runInBackground = [this](NameSearch::Job job) { s.f.jobs.push_back(std::move(job)); }, .userIgnoreFile = {}},
        s.f.session, s.servers, s.languages};

    // The last of these is in front, with the cursor in the first "size".
    // With `program` instead of the test's own.
    Setup(std::string_view toOpen, const std::string& a, const std::string& b = "", const std::string& c = "",
          const std::string& program = OSMIUM_TEST_PROGRAM)
    {
        writeLanguage(s.languagesFolder,
                      R"({ "command": )" + Json(program).write(false) + R"(, "args": ["server"] })");
        REQUIRE(s.languages.load(s.languagesFolder).empty());
        write("a", a);
        write("b", b);
        write("c", c);
        rename.setFolder(s.f.folder);
        s.f.load(toOpen);
        for (const auto& file : s.f.session.files())
        {
            file->highlighter.setLexer(s.languages.lexerFor(file->buffer.path()));
        }
        s.servers.update();
        REQUIRE(s.wait([&] {
            return std::ranges::all_of(s.f.session.files(), [](const auto& f) { return !f->problems.all().empty(); });
        }));
        state().setCursor(s.f.text().find("size") + 1, false);
    }
    void write(const char* name, const std::string& text)
    {
        std::ofstream(s.f.file(name), std::ios::binary) << text;
    }
    TextState& state()
    {
        return s.f.workspace.activeTab()->view()->state;
    }
    std::string text(const char* name)
    {
        return s.file(name)->buffer.text().text();
    }
    std::string message()
    {
        return s.f.session.message() ? s.f.session.message()->text : "";
    }
    void start()
    {
        s.f.session.clearMessage();
        const Tab& tab = *s.f.workspace.activeTab();
        rename.start(tab.view()->file.number, [this, number = tab.number]() -> TextState* {
            Tab* now = s.f.workspace.activeTab();
            return now && now->number == number ? &now->view()->state : nullptr;
        });
        REQUIRE(s.wait([&] { return rename.isTyping() || s.f.session.message(); }));
    }
    void type(const char* name)
    {
        rename.name().type(name);
        rename.edited();
    }
    // Until it's done or refused.
    void accept()
    {
        s.f.session.clearMessage();
        rename.accept();
        REQUIRE(s.wait([&] {
            s.f.runAll();
            return !rename.isTyping() || !rename.problem().empty() || !questions.empty();
        }));
        s.f.runAll();
    }
};

std::string show(const std::vector<TextRange>& ranges)
{
    std::string all;
    for (const TextRange& range : ranges)
    {
        all += std::to_string(range.start) + " ";
    }
    return all;
}

} // namespace

TEST_CASE("names: in comments, strings and macros")
{
    Languages languages;
    std::shared_ptr<Lexer> lexer = languages.lexerFor("a.cpp");
    REQUIRE(lexer);
    auto find = [&](std::string_view text) { return findNames(text, "size", *lexer); };
    CHECK(show(find("size // size\n/* size\nsize */ size \"size\"").inComments) == "8 16 21 35 ");
    CHECK(find("sizes Size my_size size").inComments.empty());
    CHECK(show(find("// sizes Size my_size size").inComments) == "22 ");
    CHECK(show(find("#include \"size.h\" // size\n#include <size>\n\"size\"").inComments) == "21 43 ");

    CHECK(show(find("#define A size\nsize").inMacros) == "10 ");
    CHECK(show(find("#  define A(x) \\\n  size + size\nsize").inMacros) == "19 26 ");
    CHECK(find("#  define A(x) \\\n  size + size\nsize").macros == 1);
    CHECK(find("#define A size\n#define B 1\n#define C size\r\n").macros == 2);
    CHECK(find("#define size 1").inMacros.empty());
    CHECK(find("#define A(size) size").inMacros.empty());
    CHECK(show(find("#define A(size) size\n#define B size").inMacros) == "31 ");
    CHECK(find("#if size").inMacros.empty());
    CHECK(find("#define A \"size\"").inMacros.empty());
    CHECK(show(find("#define A \"size\"").inComments) == "11 ");
}

TEST_CASE("rename: typed in the text")
{
    Setup t("a", "int size = 1;\nuse(size, sizes);");
    t.start();
    REQUIRE(t.rename.isTyping());
    CHECK(t.rename.isTypingIn(t.state()));
    CHECK(t.state().primaryCursor().start() == 4);
    CHECK(t.state().primaryCursor().end() == 8);
    t.type("co");
    CHECK(t.s.f.text() == "int co = 1;\nuse(co, sizes);");
    CHECK(t.rename.places().size() == 2);
    CHECK(t.rename.places()[1] == TextRange{16, 18});
    CHECK(t.rename.typedPlace() == TextRange{4, 6});
    CHECK(t.state().primaryCursor().head == 6);
    CHECK_FALSE(t.s.f.buffer().modified());
    // The server has the old one meanwhile.
    t.s.servers.update();
    t.rename.update();
    CHECK(t.rename.isTyping());

    CHECK(t.rename.click(5, false));
    CHECK(t.state().primaryCursor().head == 5);
    CHECK(t.rename.click(100, true));
    CHECK(t.state().primaryCursor().end() == 6);
    CHECK_FALSE(t.rename.click(9, false));

    // Undo is only for the name.
    t.rename.name().undo();
    t.rename.edited();
    CHECK(t.s.f.text() == "int size = 1;\nuse(size, sizes);");
    t.type("");
    t.rename.name().selectAll();
    t.rename.name().type("x");
    t.rename.edited();
    t.rename.cancel();
    CHECK_FALSE(t.rename.isTyping());
    CHECK(t.s.f.text() == "int size = 1;\nuse(size, sizes);");
    CHECK(t.state().primaryCursor().head == 5);
    CHECK_FALSE(t.state().primaryCursor().hasSelection());

    // The same or an empty name changes nothing.
    t.start();
    t.rename.accept();
    CHECK_FALSE(t.rename.isTyping());
    CHECK_FALSE(t.s.f.buffer().modified());
    CHECK(t.done == 0);
}

TEST_CASE("rename: in open files, and undone")
{
    Setup t("ba", "int size = 1;\nuse(size);", "decl size");
    t.start();
    t.type("count");
    t.answer = false;
    t.accept();
    REQUIRE(t.questions.size() == 1);
    CHECK(t.questions[0] ==
          "Rename 'size' to 'count' in 3 places in 2 files? Files that aren't open are changed on disk at once.");
    CHECK(t.rename.isTyping()); // back to typing
    CHECK(t.text("b") == "decl size");

    t.questions.clear();
    t.answer = true;
    t.rename.click(6, false);
    t.accept();
    CHECK_FALSE(t.rename.isTyping());
    CHECK(t.text("a") == "int count = 1;\nuse(count);");
    CHECK(t.text("b") == "decl count");
    CHECK(t.message() == "Renamed 3 places in 2 files");
    CHECK(t.done == 1);
    CHECK(t.s.f.buffer().modified());
    CHECK(t.state().primaryCursor().head == 6);
    CHECK(t.s.f.onDisk("b") == "decl size");

    t.rename.undo();
    CHECK(t.text("a") == "int size = 1;\nuse(size);");
    CHECK(t.text("b") == "decl size");
    CHECK(t.message() == "Took back the rename in 2 files");
    CHECK_FALSE(t.s.f.buffer().modified());
    t.rename.undo();
    CHECK(t.message() == "There's no rename to undo");
}

TEST_CASE("rename: the list of references goes by the new name")
{
    Setup t("ba", "int size = 1;", "decl size size");
    auto list = [&](const std::string& name, const char* file, lsp::Range range) {
        t.references.show({.name = name, .folder = {}, .references = {{t.s.f.file(file), range}}}, false, [] {});
        t.s.f.runAll();
    };
    auto renameIt = [&] {
        t.start();
        t.type("count");
        t.accept();
        CHECK(t.text("a") == "int count = 1;");
    };
    list("size", "b", {{0, 5}, {0, 9}});
    renameIt();
    CHECK(t.references.summary().starts_with("count: 1 reference "));
    t.references.update();
    CHECK(t.references.target(t.references.row(1)).text == "count");
    t.rename.undo();
    t.references.update();
    CHECK(t.references.summary().starts_with("size: 1 reference "));
    CHECK(t.references.target(t.references.row(1)).text == "size");

    // Another one of that name.
    t.questions.clear();
    list("size", "a", {{0, 0}, {0, 3}});
    renameIt();
    CHECK(t.references.summary().starts_with("size: "));
}

TEST_CASE("rename: refused")
{
    Setup t("a", "int size = 1;");
    t.start();
    t.type("1");
    t.accept();
    CHECK(t.rename.isTyping());
    CHECK(t.rename.problem() == "Not a name");
    CHECK(t.s.f.text() == "int 1 = 1;");
    t.type("x");
    CHECK(t.rename.problem().empty());
    t.rename.cancel();

    // The user has gone on meanwhile.
    t.s.f.session.clearMessage();
    const Tab& tab = *t.s.f.workspace.activeTab();
    t.rename.start(tab.view()->file.number, [&] { return &t.state(); });
    t.state().setCursor(0, false);
    int tasks = 0;
    t.s.wait([&] { return ++tasks > 1; });
    CHECK_FALSE(t.rename.isTyping());
    CHECK_FALSE(t.s.f.session.message());

    // Not a name.
    t.state().setCursor(10, false);
    t.state().setCursor(9, false);
    t.start();
    CHECK(t.message() == "This can't be renamed");
}

TEST_CASE("rename: refused for what the server or the folder says")
{
    SUBCASE("a file outside the folder")
    {
        Setup t("ba", "int size = 1;", "decl size");
        t.rename.setFolder(t.s.f.folder / "other");
        t.start();
        t.type("x");
        t.accept();
        CHECK(t.rename.problem().starts_with("Also used outside the folder, in "));
        CHECK(t.text("b") == "decl size");
    }
    SUBCASE("still indexing")
    {
        Setup t("a", "index size");
        t.start();
        CHECK_FALSE(t.rename.isTyping());
        CHECK(t.message() == "clangd is still indexing the project. Try again when it's done");
    }
    SUBCASE("read-only")
    {
        Setup t("c", "", "", "int size = 1;");
        t.s.f.session.open(t.s.f.file("b"), {}, FileSession::OpenAs::ReadOnly);
        t.s.f.runAll();
        t.start();
        CHECK(t.message() == "This file is read-only");
    }
}

TEST_CASE("rename: ended by something else")
{
    Setup t("a", "int size = 1;");
    t.start();
    t.type("x");
    SUBCASE("the text is edited")
    {
        t.s.f.session.files()[0]->buffer.edit({{0, 0, "y"}});
        t.rename.update();
        CHECK(t.s.f.text() == "yint size = 1;");
    }
    SUBCASE("there's no server any more")
    {
        t.s.servers.setEnabled(false);
        t.rename.update();
        CHECK(t.s.f.text() == "int size = 1;");
    }
    SUBCASE("the file is closed")
    {
        t.s.f.workspace.closeTab(t.s.f.tab(0));
        t.rename.update();
        CHECK(t.s.f.session.files().empty());
    }
    CHECK_FALSE(t.rename.isTyping());
}

TEST_CASE("rename: comments and strings, also of files that aren't open")
{
    Setup t("a", "int size; // the size", "// size size\nint size;", "#include \"size\"\nchar* c = \"a size\";");
    t.start();
    t.rename.toggleInComments();
    t.type("n");
    CHECK(t.s.f.text() == "int n; // the n");
    SUBCASE("in all files")
    {
        t.accept();
        REQUIRE(t.questions.size() == 1);
        CHECK(t.questions[0].starts_with("Rename 'size' to 'n' in 5 places in 3 files?"));
        CHECK(t.s.f.text() == "int n; // the n");
        CHECK(t.s.f.onDisk("b") == "// n n\nint size;"); // as the server doesn't know the last one
        CHECK(t.s.f.onDisk("c") == "#include \"size\"\nchar* c = \"a n\";");
        CHECK(t.message() == "Renamed 5 places in 3 files");
        CHECK(t.changedOnDisk == "bc");
        t.rename.undo();
        t.s.f.runAll();
        CHECK(t.s.f.onDisk("b") == "// size size\nint size;");
        CHECK(t.s.f.text() == "int size; // the size");
    }
    SUBCASE("one can't be written")
    {
        std::filesystem::permissions(t.s.f.file("c"), std::filesystem::perms::owner_read);
        t.accept();
        CHECK(t.message() == "Nothing was renamed: c can't be written");
        CHECK(t.s.f.onDisk("b") == "// size size\nint size;");
        CHECK(t.s.f.text() == "int size; // the size");
        CHECK(t.done == 0);
        std::filesystem::permissions(t.s.f.file("c"), std::filesystem::perms::owner_all);
    }
    SUBCASE("as usual")
    {
        t.rename.cancel();
        t.usuallyInComments = true;
        t.start();
        CHECK(t.rename.isInComments());
        t.rename.toggleInComments();
        CHECK_FALSE(t.rename.isInComments());
        t.rename.cancel();
    }
}

TEST_CASE("rename: a local name's only in this file")
{
    // Only clangd is asked about that, so that's what it's called.
    std::filesystem::path program = OSMIUM_TEST_PROGRAM;
    std::filesystem::path folder = std::filesystem::temp_directory_path() / "osmium-rename-test";
    std::filesystem::path clangd = folder / ("clangd" + program.extension().string());
    std::filesystem::create_directories(folder);
    std::filesystem::copy_file(program, clangd, std::filesystem::copy_options::overwrite_existing);
    Setup t("a", "local size; // size\n#define A size", "// size", "", clangd.string());
    t.usuallyInComments = true;
    t.start();
    t.type("n");
    t.accept();
    CHECK(t.questions.empty());
    CHECK(t.s.f.onDisk("b") == "// size");
    CHECK(t.message() == "Renamed 3 places in 1 file"); // this server even knows macros
    CHECK(t.notices.empty());
    t.s.servers.setEnabled(false); // it's running, and can't be deleted before
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
}

TEST_CASE("rename: macros are only told about")
{
    Setup t("a", "int size;", "#define A size\n#define B size + size");
    t.start();
    t.type("n");
    t.accept();
    CHECK(t.message() == "Renamed 1 place in 1 file");
    REQUIRE(t.notices.size() == 1);
    CHECK(t.notices[0].text == "'size' is also in 2 macro definitions, where it wasn't renamed.");
    REQUIRE(t.notices[0].buttons.size() == 1);
    t.notices[0].buttons[0].run();
    REQUIRE(t.shown);
    CHECK(t.shown->references.size() == 3);
    CHECK(t.shown->references[2].range.start == lsp::Position{1, 17});
    CHECK(t.shown->kind == ReferenceList::Kind::MacroDefinitions);
}
