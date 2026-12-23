#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "TextHelpers.h"

#include "editor/Brackets.h"
#include "editor/Languages.h"

#include <deque>
#include <memory>
#include <string>
#include <string_view>

using namespace osmium::editor;
using namespace osmium::editor::testing;

namespace {

struct Fixture
{
    Languages languages;
    Buffer buffer;
    TextState state;
    Highlighter highlighter;
    std::deque<BracketMatcher::Job> jobs;
    int changed = 0;
    int moved = 0;
    std::shared_ptr<BracketMatcher> matcher = std::make_shared<BracketMatcher>(BracketMatcher::Host{
        .runInBackground = [this](BracketMatcher::Job job) { jobs.push_back(std::move(job)); },
        .changed = [this] { ++changed; },
        .moved = [this] { ++moved; },
    });

    explicit Fixture(std::string_view text) : buffer(makeBuffer(text)), state(buffer), highlighter(buffer)
    {
        highlighter.setLexer(languages.lexerFor("a.cpp"));
        highlighter.catchUp(text.size() + 1);
    }
    // "offset partner", or "none", with the cursor there.
    std::string at(size_t offset)
    {
        state.setCursor(offset, false);
        return now();
    }
    std::string now()
    {
        matcher->update(&state, &highlighter);
        const auto& match = matcher->match();
        return !match            ? "none"
               : !match->isKnown ? std::to_string(match->offset) + " ?"
               : match->partner  ? std::to_string(match->offset) + " " + std::to_string(*match->partner)
                                 : std::to_string(match->offset) + " alone";
    }
    void runJobs()
    {
        while (!jobs.empty())
        {
            BracketMatcher::Job job = std::move(jobs.front());
            jobs.pop_front();
            job()();
        }
    }
};

std::string filler(size_t lines)
{
    std::string text;
    for (size_t i = 0; i < lines; ++i)
    {
        text += "    f(\"}\"); // }\n";
    }
    return text;
}

} // namespace

TEST_CASE("brackets: the one at the cursor, and its other one")
{
    Fixture f("f(a[1], \")\") } '{'\n{\n} // }");
    //         0123456789 0 1 2 3
    CHECK(f.at(0) == "none");
    CHECK(f.at(1) == "1 11");
    CHECK(f.at(2) == "1 11");
    CHECK(f.at(3) == "3 5");
    CHECK(f.at(6) == "5 3");
    CHECK(f.at(9) == "none"); // in a string
    CHECK(f.at(12) == "11 1");
    CHECK(f.at(13) == "13 alone");
    CHECK(f.at(16) == "none"); // a character
    CHECK(f.at(19) == "19 21");
    CHECK(f.at(22) == "21 19");
    CHECK(f.at(27) == "none"); // a comment, at the end
    CHECK(f.jobs.empty());
}

TEST_CASE("brackets: going to the other one and back")
{
    Fixture f("f(a)");
    for (auto [from, to] : {std::pair(1, 3), std::pair(3, 1), std::pair(2, 4), std::pair(4, 2)})
    {
        f.at(static_cast<size_t>(from));
        f.matcher->goToPartner();
        CHECK(head(f.state) == static_cast<size_t>(to));
    }
    f.at(0);
    f.matcher->goToPartner();
    CHECK(head(f.state) == 0);
}

TEST_CASE("brackets: far apart, a worker looks")
{
    std::string text = "{\n" + filler(20'000) + "}\n)";
    Fixture f(text);
    size_t end = text.size() - 3;
    CHECK(f.at(0) == "0 ?");
    f.matcher->goToPartner();
    CHECK(head(f.state) == 0);
    CHECK(f.now() == "0 ?");
    CHECK(f.jobs.size() == 1); // still the same
    f.runJobs();
    CHECK(f.changed == 1);
    CHECK(f.moved == 1);
    CHECK(head(f.state) == end);
    CHECK(f.now() == std::to_string(end) + " ?");
    f.runJobs();
    CHECK(f.now() == std::to_string(end) + " 0");
    CHECK(f.at(text.size()) == std::to_string(text.size() - 1) + " ?");
    f.runJobs();
    CHECK(f.now() == std::to_string(text.size() - 1) + " alone");
}

TEST_CASE("brackets: a search that isn't wanted any more")
{
    std::string text = "{\n" + filler(20'000) + "}";
    Fixture f(text);
    CHECK(f.at(0) == "0 ?");
    CHECK(f.at(10) == "none");
    f.runJobs();
    CHECK(f.now() == "none");
    CHECK(f.at(0) == "0 ?");
    f.state.type("{");
    CHECK(f.now() == "1 ?");
    f.runJobs();
    CHECK(f.now() == "1 " + std::to_string(text.size()));
    CHECK(f.at(0) == "0 ?");
    f.matcher->update(nullptr, nullptr); // the file is closed
    f.runJobs();
    CHECK(!f.matcher->match());
    CHECK(f.at(0) == "0 ?");
    f.matcher.reset();
    f.runJobs();
    CHECK(f.changed == 1);
}

TEST_CASE("brackets: without colors yet, or a language")
{
    Fixture f("{\n}");
    f.highlighter.setLexer(nullptr);
    CHECK(f.at(0) == "none");
    std::string text = "f\n" + filler(40'000) + "{}";
    Fixture late(text);
    late.highlighter.setLexer(nullptr);
    late.highlighter.setLexer(late.languages.lexerFor("a.cpp"));
    CHECK(late.at(text.size() - 2) == std::to_string(text.size() - 2) + " ?");
    late.runJobs();
    CHECK(late.now() == std::to_string(text.size() - 2) + " " + std::to_string(text.size() - 1));
}
