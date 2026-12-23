#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "editor/Highlighter.h"
#include "editor/Highlighting.h"
#include "editor/Languages.h"
#include "editor/TextState.h"

#include <deque>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>

using namespace osmium::editor;
using osmium::buffer::Rope;

namespace {

struct Fixture
{
    Languages languages;
    Buffer buffer;
    TextState state;
    Highlighter highlighter;
    std::shared_ptr<Lexer> lexer = languages.lexerFor("a.cpp");

    explicit Fixture(std::string_view text)
        : buffer(Document{.path = {}, .text = Rope(text), .stamp = {}, .realPath = {}}), state(buffer), highlighter(buffer)
    {
        highlighter.setLexer(lexer);
    }

    // How many lines are colored as they'd be by reading all of the text,
    // from the first one on.
    size_t rightLines()
    {
        const Rope& text = buffer.text();
        Lexer::State before = Lexer::start;
        for (size_t line = 0; line < text.lineCount(); ++line)
        {
            std::string contents = text.text(text.lineStart(line), text.lineEnd(line));
            std::vector<Lexer::Token> expected;
            before = lexer->read(contents, before, &expected);
            std::vector<Lexer::Token> tokens;
            highlighter.read(line, contents, tokens);
            if (tokens != expected)
            {
                return line;
            }
        }
        return text.lineCount();
    }
    bool isRight()
    {
        return rightLines() == buffer.text().lineCount();
    }
    void replace(size_t start, size_t end, std::string_view text)
    {
        state.setSelection(start, end);
        state.paste(text);
    }
};

std::string lines(size_t count, std::string_view line)
{
    std::string text;
    for (size_t i = 0; i < count; ++i)
    {
        text += line;
        text += '\n';
    }
    return text;
}

constexpr size_t enough = 100'000'000;

} // namespace

TEST_CASE("highlighter: a comment opened and closed again")
{
    Fixture f(lines(1000, "int a; \"c\""));
    CHECK(f.rightLines() == 1); // the first state is known without reading anything
    f.highlighter.catchUp(enough);
    CHECK(f.isRight());
    CHECK(!f.highlighter.startWork());

    f.replace(0, 0, "/*");
    CHECK(!f.isRight());
    f.highlighter.catchUp(enough);
    CHECK(f.isRight());
    f.state.undo();
    f.highlighter.catchUp(enough);
    CHECK(f.isRight());
    f.state.type("int\n");
    f.highlighter.catchUp(1); // the lines after it are as before
    CHECK(f.isRight());
}

TEST_CASE("highlighter: a worker does the rest")
{
    Fixture f(lines(500'000, "int a; /* b */ \"c\""));
    f.highlighter.catchUp(1000);
    size_t right = f.rightLines();
    CHECK(right > 40);
    CHECK(right < 100);

    std::optional<Highlighter::Work> work = f.highlighter.startWork();
    REQUIRE(work);
    CHECK(!f.highlighter.startWork()); // one at a time
    uint64_t version = f.highlighter.version();
    f.highlighter.finish(Highlighter::run(std::move(*work)));
    CHECK(f.highlighter.version() != version);
    right = f.rightLines();
    CHECK(right > 200'000);
    CHECK(right < 300'000);

    // What was found below an edit isn't used, but what's above it is.
    work = f.highlighter.startWork();
    REQUIRE(work);
    f.replace(f.buffer.text().lineStart(right + 1000), f.buffer.text().lineStart(right + 1000), "/*\n\n");
    f.highlighter.finish(Highlighter::run(std::move(*work)));
    CHECK(f.rightLines() == right + 1002); // of those added, the second is empty
    while ((work = f.highlighter.startWork()))
    {
        f.highlighter.finish(Highlighter::run(std::move(*work)));
    }
    CHECK(f.isRight());
}

TEST_CASE("highlighter: another language while a worker is busy")
{
    Fixture f(lines(100, "int a;"));
    std::optional<Highlighter::Work> work = f.highlighter.startWork();
    REQUIRE(work);
    f.lexer = f.languages.lexerFor("a.cs");
    f.highlighter.setLexer(f.lexer);
    f.highlighter.finish(Highlighter::run(std::move(*work)));
    CHECK(f.rightLines() == 1);
    f.highlighter.catchUp(enough);
    CHECK(f.isRight());

    f.highlighter.setLexer(nullptr);
    f.replace(0, 0, "/*\n");
    std::vector<Lexer::Token> tokens = {{1, TextKind::Type}};
    f.highlighter.read(0, "int", tokens);
    CHECK(tokens.empty());
    CHECK(!f.highlighter.startWork());
}

TEST_CASE("highlighter: any edits, at any time, end with the right colors")
{
    const std::vector<std::string> pieces = {"/*",  "*/", "\n",  "\"", "R\"(", ")\"", "\\\n", "#define ",
                                             "int", "//", "\n\n", "a",  " ",    "'",   "R\"x(", ")x\""};
    std::minstd_rand random(7);
    auto below = [&](size_t limit) { return random() % limit; };
    for (int round = 0; round < 60; ++round)
    {
        std::string text;
        for (size_t i = below(300); i > 0; --i)
        {
            text += pieces[below(pieces.size())];
        }
        Fixture f(text);
        std::optional<Highlighter::Work> work;
        for (int step = 0; step < 80; ++step)
        {
            size_t size = f.buffer.text().size();
            switch (below(6))
            {
            case 0:
            case 1: f.replace(below(size + 1), std::min(size, below(size + 1)), pieces[below(pieces.size())]); break;
            case 2:
            {
                size_t start = below(size + 1);
                f.replace(start, std::min(size, start + below(20)), pieces[below(pieces.size())]);
                break;
            }
            case 3: f.highlighter.catchUp(below(200)); break;
            case 4:
                f.state.setCursor(below(size + 1), false);
                f.state.addCursor(below(size + 1));
                below(2) == 0 ? f.state.type("/*\n") : void(f.state.undo());
                break;
            case 5:
                if (work)
                {
                    f.highlighter.finish(Highlighter::run(std::move(*work)));
                    work.reset();
                }
                else
                {
                    work = f.highlighter.startWork();
                }
                break;
            }
        }
        f.highlighter.catchUp(enough);
        CHECK(f.isRight());
    }
}

TEST_CASE("highlighting: every open file, in the language its name calls for")
{
    std::deque<FileSession::Job> jobs;
    FileSession session(
        {
            .runInBackground = [&](FileSession::Job job) { jobs.push_back(std::move(job)); },
            .askUnsaved = {},
            .askOverwrite = {},
            .opened = [](uint64_t) {},
            .show = [](uint64_t) {},
            .saved = {},
            .watch = [] {},
            .changed = [] {},
        },
        4);
    auto runJobs = [&] {
        while (!jobs.empty())
        {
            FileSession::Job job = std::move(jobs.front());
            jobs.pop_front();
            job()();
        }
    };
    Languages languages;
    int changes = 0;
    Highlighting highlighting({.runInBackground = [&](FileSession::Job job) { jobs.push_back(std::move(job)); },
                               .changed =
                                   [&] {
                                       ++changes;
                                       highlighting.update();
                                   }},
                              session, languages);
    std::filesystem::path path = std::filesystem::temp_directory_path() / "osmium-highlighting-test.cpp";
    std::string text = lines(100'000, "int a;");
    std::array<std::string_view, 1> contents = {text};
    REQUIRE(osmium::writeFile(path, contents));
    session.open(path);
    runJobs();
    REQUIRE(session.files().size() == 1);
    Highlighter& highlighter = session.files()[0]->highlighter;
    std::vector<Lexer::Token> tokens;
    highlighting.update();
    highlighter.read(99'999, "int", tokens);
    CHECK(tokens.empty());
    runJobs();
    CHECK(changes == 1);
    highlighter.read(99'999, "int", tokens);
    CHECK(tokens == std::vector<Lexer::Token>{{3, TextKind::Type}});

    // Closed while a worker is busy with it.
    session.files()[0]->buffer.setPath("a.cs");
    highlighting.update();
    session.close(session.files()[0]->number);
    runJobs();
    CHECK(changes == 1);
    std::filesystem::remove(path);
}
