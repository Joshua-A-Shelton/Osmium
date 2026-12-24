// What servers report about a file, and what they're told about it, while
// it's edited. And notices.

#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "editor/FileProblems.h"
#include "editor/Notices.h"
#include "editor/ServerText.h"
#include "editor/TextState.h"

#include <random>
#include <string>

using namespace osmium;
using namespace osmium::editor;
using namespace std::chrono_literals;

namespace {

Buffer bufferWith(const std::string& text)
{
    return Buffer(Document{.text = buffer::Rope(text)}, 4);
}

// "error 3-6, hint 8-8"
std::string shown(const FileProblems& problems)
{
    std::string text;
    for (const Problem& problem : problems.all())
    {
        text += (text.empty() ? "" : ", ") + problem.message + " " + std::to_string(problem.range.start) + "-" +
                std::to_string(problem.range.end);
    }
    return text;
}

} // namespace

TEST_CASE("file problems: stay with their text")
{
    Buffer buffer = bufferWith("int x = y;\n");
    TextState state(buffer);
    FileProblems problems(buffer);
    problems.set({{{8, 9}, lsp::Severity::Error, "y", ""}, {{4, 5}, lsp::Severity::Warning, "x", ""}});
    CHECK(shown(problems) == "x 4-5, y 8-9");
    CHECK(problems.errorCount() == 1);
    CHECK(problems.warningCount() == 1);
    uint64_t version = problems.version();

    auto replace = [&](size_t start, size_t end, const char* text) {
        state.setSelection(start, end);
        state.type(text);
    };
    SUBCASE("typed before")
    {
        replace(0, 0, "ab");
        CHECK(shown(problems) == "x 6-7, y 10-11");
        CHECK(problems.version() == version);
    }
    SUBCASE("typed at its start and end")
    {
        replace(8, 8, "q");
        CHECK(shown(problems) == "x 4-5, y 9-10");
        replace(10, 10, "q");
        CHECK(shown(problems) == "x 4-5, y 9-10");
    }
    SUBCASE("deleted")
    {
        replace(7, 10, "");
        CHECK(shown(problems) == "x 4-5");
        CHECK(problems.errorCount() == 0);
        CHECK(problems.version() != version);
    }
    SUBCASE("deleted in part")
    {
        problems.set({{{4, 9}, lsp::Severity::Error, "all", ""}});
        replace(0, 6, "");
        CHECK(shown(problems) == "all 0-3");
        replace(2, 4, "");
        CHECK(shown(problems) == "all 0-2");
    }
    SUBCASE("undone")
    {
        replace(0, 4, "");
        state.undo();
        CHECK(shown(problems) == "x 4-5, y 8-9");
    }
}

TEST_CASE("file problems: ranges stay in the text, whatever is done to it")
{
    std::mt19937 random(7);
    Buffer buffer = bufferWith(std::string(200, 'a'));
    TextState state(buffer);
    FileProblems problems(buffer);
    for (int i = 0; i < 3000; ++i)
    {
        size_t size = buffer.text().size();
        if (i % 50 == 0)
        {
            std::vector<Problem> some;
            for (int n = 0; n < 10; ++n)
            {
                size_t start = random() % (size + 1);
                some.push_back({{start, start + random() % (size - start + 1)}, lsp::Severity::Error, "p", ""});
            }
            problems.set(some);
        }
        size_t start = random() % (size + 1);
        state.setSelection(start, std::min(size, start + random() % 8));
        state.type(std::string(random() % 8, 'b'));
        size_t before = 0;
        for (const Problem& problem : problems.all())
        {
            REQUIRE(problem.range.start <= problem.range.end);
            REQUIRE(problem.range.end <= buffer.text().size());
            REQUIRE(problem.range.start >= before); // still sorted
            before = problem.range.start;
        }
    }
}

TEST_CASE("file problems: the next one, without hints")
{
    Buffer buffer = bufferWith("0123456789");
    FileProblems problems(buffer);
    problems.set({{{2, 3}, lsp::Severity::Warning, "a", ""},
                  {{4, 5}, lsp::Severity::Hint, "b", ""},
                  {{6, 7}, lsp::Severity::Warning, "d", ""},
                  {{6, 7}, lsp::Severity::Error, "c", ""}});
    CHECK(shown(problems) == "a 2-3, b 4-5, c 6-7, d 6-7"); // the worse first
    CHECK(problems.next(0, true)->message == "a");
    CHECK(problems.next(2, true)->message == "c");
    CHECK(problems.next(6, true) == nullptr);
    CHECK(problems.next(10, false)->message == "c");
    CHECK(problems.next(6, false)->message == "a");
    CHECK(problems.next(2, false) == nullptr);
}

TEST_CASE("server text: the edits lead from one version to the next")
{
    for (lsp::PositionEncoding encoding : {lsp::PositionEncoding::Utf8, lsp::PositionEncoding::Utf16})
    {
        std::mt19937 random(11);
        Buffer buffer = bufferWith("one\ntwo ü\r\nthree 𝄞 x\n");
        TextState state(buffer);
        ServerText text(buffer);
        state.type("not noted yet");
        CHECK_FALSE(text.hasChanges());
        text.start(1, {.encoding = encoding, .takesChanges = true}, 1);
        buffer::Rope server = buffer.text(); // what it has
        const char* typed[] = {"", "x", "\n", "ü", "𝄞𝄞", "a\r\nb"};
        int64_t version = 1;
        for (int i = 0; i < 2000; ++i)
        {
            auto place = [&] { return buffer.offsetAtColumn(random() % buffer.text().lineCount(), random() % 12); };
            size_t start = place();
            state.setSelection(start, random() % 3 == 0 ? place() : start);
            random() % 5 == 0 ? void(state.undo()) : state.type(typed[random() % std::size(typed)]);
            if (random() % 4 != 0)
            {
                continue;
            }
            for (const lsp::TextChange& change : text.take(++version))
            {
                size_t from = change.range ? lsp::offsetOf(server, change.range->start, encoding) : 0;
                size_t to = change.range ? lsp::offsetOf(server, change.range->end, encoding) : server.size();
                server = server.replaced(from, to, change.text);
            }
            REQUIRE(server.text() == buffer.text().text());
            REQUIRE_FALSE(text.hasChanges());
        }
        CHECK(text.version() == version);
    }
}

TEST_CASE("server text: the whole text, where that's better")
{
    Buffer buffer = bufferWith("abc");
    TextState state(buffer);
    ServerText text(buffer);
    text.start(1, {.takesChanges = false}, 1);
    state.type("x");
    std::vector<lsp::TextChange> changes = text.take(2);
    REQUIRE(changes.size() == 1);
    CHECK_FALSE(changes[0].range);
    CHECK(changes[0].text == "xabc");

    text.start(2, {.takesChanges = true}, 3);
    for (int i = 0; i < 1500; ++i)
    {
        state.type("y");
    }
    changes = text.take(4);
    REQUIRE(changes.size() == 1);
    CHECK(changes[0].text == buffer.text().text());
    state.type("z"); // and then edits again
    changes = text.take(5);
    REQUIRE(changes.size() == 1);
    CHECK(changes[0].range);
    text.stop();
    state.type("z");
    CHECK_FALSE(text.hasChanges());
}

TEST_CASE("notices: go by themselves, unless there's something to do")
{
    Notices notices;
    Notices::Clock::time_point now;
    auto texts = [&] {
        std::string all;
        for (const Notice& notice : notices.all())
        {
            all += notice.text;
        }
        return all;
    };
    CHECK_FALSE(notices.dueAt());
    notices.add({.about = "x", .text = "a"}, now);
    notices.add({.about = "y", .text = "b", .buttons = {{"Do", "do.it"}}}, now);
    notices.add({.text = "c"}, now + 1s);
    CHECK(texts() == "abc");
    REQUIRE(notices.dueAt());
    notices.removeOld(*notices.dueAt());
    CHECK(texts() == "bc");
    notices.add({.about = "y", .text = "d", .stays = true}, now); // instead of b
    CHECK(texts() == "cd");
    notices.removeOld(now + 24h);
    CHECK(texts() == "d");
    CHECK_FALSE(notices.dueAt());
    notices.close(notices.all()[0].number);
    CHECK(texts().empty());
    for (char c = 'a'; c <= 'z'; ++c)
    {
        notices.add({.text = std::string(1, c)}, now);
    }
    CHECK(texts() == "wxyz"); // no more than fit
}
