#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "editor/Finder.h"

#include <deque>
#include <memory>
#include <string>

using namespace osmium::editor;

namespace {

struct Fixture
{
    Buffer buffer;
    TextState state;
    FindSettings settings;
    std::deque<Finder::Job> jobs;
    std::string told;
    std::shared_ptr<Finder> finder;

    explicit Fixture(std::string_view text)
        : buffer(Document{.path = {}, .text = osmium::buffer::Rope(text), .stamp = {}, .realPath = {}}), state(buffer)
    {
        finder = std::make_shared<Finder>(settings, Finder::Host{
                                                        .runInBackground = [this](Finder::Job job) { jobs.push_back(std::move(job)); },
                                                        .changed = [] {},
                                                        .moved = [this] { finder->update(); }, // as the window does
                                                        .tell = [this](const std::string& message) { told += message; },
                                                    });
        finder->setTextState(&state);
    }
    void runAll()
    {
        while (!jobs.empty())
        {
            Finder::Job job = std::move(jobs.front());
            jobs.pop_front();
            job()();
        }
    }
    void type(const char* query)
    {
        settings.query.text = query;
        finder->request(Finder::Step::Nearest);
    }
    void step(Finder::Step step)
    {
        finder->request(step);
        runAll();
    }
    // The starts of the matches, the current one with a star.
    std::string show() const
    {
        std::string out;
        for (size_t i = 0; i < finder->matches().size(); ++i)
        {
            out += (i == 0 ? "" : " ") + std::to_string(finder->matches()[i].start) + (finder->current() == i ? "*" : "");
        }
        return out;
    }
    std::string text() const
    {
        return buffer.text().text();
    }
};

using Step = Finder::Step;

} // namespace

TEST_CASE("finder: goes to the nearest match while the query is typed")
{
    Fixture f("cat car cart cat");
    f.finder->setShown(true);
    CHECK(f.jobs.empty()); // nothing to look for
    f.state.setCursor(5, false);
    f.type("c");
    f.runAll();
    CHECK(f.show() == "0 4 8* 13");
    f.type("cat");
    f.runAll();
    CHECK(f.show() == "0 13*");
    f.type("car");
    f.runAll();
    CHECK(f.show() == "4 8*"); // still from where it began, not from 13
    f.type("card");
    f.runAll();
    CHECK(f.show() == "");
    CHECK(f.state.primaryCursor() == Cursor{5, 5, std::nullopt}); // back there
    f.type("cat");
    f.runAll();
    f.state.setCursor(0, false); // a click
    f.type("ca");
    f.runAll();
    CHECK(f.show() == "0* 4 8 13");
    f.type("");
    CHECK(f.show() == "");
    CHECK(f.jobs.empty());
}

TEST_CASE("finder: from match to match, and round again")
{
    Fixture f("a b a b a");
    f.settings.query.text = "a";
    f.finder->setShown(true);
    f.runAll();
    CHECK(f.show() == "0 4 8"); // seen, but the cursor stays
    f.step(Step::Next);
    CHECK(f.show() == "0* 4 8");
    f.step(Step::Next);
    f.step(Step::Next);
    CHECK(f.show() == "0 4 8*");
    f.step(Step::Next);
    CHECK(f.show() == "0* 4 8");
    f.step(Step::Previous);
    CHECK(f.show() == "0 4 8*");
    f.state.setCursor(6, false);
    f.step(Step::Previous);
    CHECK(f.show() == "0 4* 8");

    // Without the box: it searches just for that, and shows nothing.
    f.finder->setShown(false);
    CHECK(f.show() == "");
    f.state.setCursor(0, false);
    f.step(Step::Next);
    f.step(Step::Next);
    CHECK(f.state.primaryCursor().start() == 4);
    CHECK(f.show() == "");
    f.settings.query.text = "z";
    f.step(Step::Next);
    CHECK(f.told == "'z' isn't here");
}

TEST_CASE("finder: what's asked for meanwhile waits for the search")
{
    Fixture f("ab ab ab");
    f.finder->setShown(true);
    f.type("a");
    f.type("ab");
    f.finder->request(Step::Next);
    CHECK(f.show() == "");
    f.runAll();
    CHECK(f.show() == "0 3* 6"); // the nearest, and then the next

    // Another text: the search for this one is worth nothing now.
    f.type("b");
    Buffer other(Document{.path = {}, .text = osmium::buffer::Rope("b"), .stamp = {}, .realPath = {}});
    TextState otherState(other);
    f.finder->setTextState(&otherState);
    f.finder->update();
    f.runAll();
    CHECK(f.show() == "0");
    CHECK(f.state.primaryCursor().start() == 3);
    f.finder->setTextState(nullptr);
    f.runAll();
    f.finder->request(Step::Next); // there's nothing to search in
    CHECK(f.jobs.empty());
}

TEST_CASE("finder: the matches move along with edits, until they're looked for again")
{
    Fixture f("ab ab ab");
    f.settings.query.text = "ab";
    f.finder->setShown(true);
    f.runAll();
    f.state.setCursor(3, false);
    f.state.type("x"); // just before a match
    CHECK(f.show() == "0 4 7");
    f.state.setCursor(5, false);
    f.state.type("-"); // inside it
    CHECK(f.show() == "0 8");
    f.finder->update();
    f.state.undo();
    f.runAll(); // the search was for the text before undo: it's done again
    CHECK(f.finder->isReady());
    CHECK(f.show() == "0 4 7");
}

TEST_CASE("finder: replacing")
{
    Fixture f("a b a b a");
    f.settings = {{.text = "a"}, "aa"};
    f.finder->setShown(true);
    f.step(Step::Replace); // nothing is selected yet: goes to the first
    CHECK(f.text() == "a b a b a");
    f.step(Step::Replace);
    CHECK(f.text() == "aa b a b a");
    CHECK(f.state.primaryCursor().start() == 5); // not in what was just put there
    f.finder->request(Step::Replace);
    f.finder->request(Step::Replace);
    f.runAll();
    CHECK(f.text() == "aa b aa b aa");

    f.settings = {{.text = "aa"}, ""};
    f.state.setCursor(4, false);
    f.step(Step::ReplaceAll);
    CHECK(f.text() == " b  b ");
    CHECK(f.told == "Replaced 3");
    CHECK(f.state.primaryCursor() == Cursor{2, 2, std::nullopt}); // still after the b's space
    f.state.undo();
    CHECK(f.text() == "aa b aa b aa");
}

TEST_CASE("finder: only in a part of the text")
{
    Fixture f("a a a a a");
    f.settings = {{.text = "a"}, "bbb"};
    f.finder->setShown(true);
    f.finder->setLimit(TextRange{2, 7});
    f.runAll();
    CHECK(f.show() == "2 4 6");
    f.state.setCursor(0, false);
    f.state.type("xx"); // before it
    CHECK(f.finder->limit() == TextRange{4, 9});
    f.finder->update();
    f.runAll();
    f.step(Step::ReplaceAll);
    CHECK(f.text() == "xxa bbb bbb bbb a");
    CHECK(f.finder->limit() == TextRange{4, 15}); // it grew
    f.finder->setLimit(std::nullopt);
    f.runAll();
    CHECK(f.show() == "2 16");
}

TEST_CASE("finder: replacing very many")
{
    std::string text;
    std::string expected;
    for (int i = 0; i < 5000; ++i)
    {
        std::string between(static_cast<size_t>(i % 1500), '.');
        text += "one" + between + "\n";
        expected += "three" + between + "\n";
    }
    Fixture f(text);
    f.settings = {{.text = "one"}, "three"};
    f.finder->setShown(true);
    size_t line = 4000;
    f.state.setCursor(f.buffer.text().lineEnd(line), false);
    size_t widest = f.buffer.widestLine();
    f.step(Step::ReplaceAll);
    CHECK(f.text() == expected);
    CHECK(f.buffer.widestLine() == std::max<size_t>(widest, 1499 + 5));
    CHECK(f.buffer.text().lineOf(f.state.primaryCursor().head) == line);
    f.state.undo();
    CHECK(f.text() == text);
    f.state.redo();
    CHECK(f.text() == expected);
}

TEST_CASE("finder: a pattern, and replacing with what its groups matched")
{
    Fixture f("ab=1, cd=22\nef=3");
    f.finder->setShown(true);
    f.settings.query.isRegex = true;
    f.settings.replacement = "$2:$1";
    f.type("(\\w+)=(\\d+)");
    f.runAll();
    CHECK(f.show() == "0* 6 12");
    f.step(Step::Replace);
    CHECK(f.text() == "1:ab, cd=22\nef=3");
    CHECK(f.show() == "6* 12");
    f.step(Step::ReplaceAll);
    CHECK(f.text() == "1:ab, 22:cd\n3:ef");
    f.state.undo();
    CHECK(f.text() == "1:ab, cd=22\nef=3");

    // Places without any text.
    f.settings.replacement = "- ";
    f.type("^");
    f.runAll();
    f.state.setCursor(0, false);
    CHECK(f.show() == "0* 12"); // it's there already
    f.step(Step::Replace);
    CHECK(f.text() == "- 1:ab, cd=22\nef=3");
    CHECK(f.show() == "0 14*");
    f.settings.replacement = ";\\n";
    f.type("$");
    f.step(Step::ReplaceAll);
    CHECK(f.text() == "- 1:ab, cd=22;\n\nef=3;\n");
}

TEST_CASE("finder: a pattern that isn't valid finds nothing, and it says why")
{
    Fixture f("a(b");
    f.settings.query.isRegex = true;
    f.settings.query.text = "a(";
    f.step(Step::Next);
    CHECK(f.told == "A ( isn't closed");
    CHECK(f.text() == "a(b");
}
