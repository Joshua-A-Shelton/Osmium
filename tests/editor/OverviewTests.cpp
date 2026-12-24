#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "editor/Languages.h"
#include "editor/Overview.h"

#include <vector>

using namespace osmium::editor;
using doctest::Approx;

TEST_CASE("minimap: a short file stays where it is, and the frame moves")
{
    MinimapLayout map({.lines = 100, .visible = 40, .top = 30}, 800, 2);
    CHECK(map.firstLine == 0);
    CHECK(map.frameTop == 60);
    CHECK(map.frameHeight == 80);
    CHECK(map.lineAt(50) == 25);
    CHECK(map.scrollFor(60) == Approx(30));
}

TEST_CASE("minimap: a long file moves along")
{
    // 400 lines fit in it, and 40 in the view.
    auto at = [](double top) { return MinimapLayout({.lines = 10'001, .visible = 40, .top = top}, 800, 2); };
    CHECK(at(0).firstLine == 0);
    CHECK(at(0).frameTop == 0);
    CHECK(at(10'000).frameTop + at(10'000).frameHeight == Approx(800)); // both at the end
    for (double top : {0.0, 1.5, 5'000.0, 10'000.0})
    {
        MinimapLayout map = at(top);
        CHECK(map.lineAt(map.frameTop) == Approx(top)); // the frame is around what's in the view
        CHECK(map.scrollFor(map.frameTop) == Approx(top));
    }
}

TEST_CASE("minimap: one line, and a view without any height")
{
    MinimapLayout one({.lines = 1, .visible = 40, .top = 0}, 800, 2);
    CHECK(one.firstLine == 0);
    CHECK(one.frameTop == 0);
    MinimapLayout none({.lines = 5, .visible = 0, .top = 0}, 0, 2);
    CHECK(none.scrollFor(3) == 0);
}

TEST_CASE("scrollbar: the thumb and the marks")
{
    ScrolledText text = {.lines = 961, .visible = 40, .top = 0};
    ScrollbarLayout start(text, 500, 10);
    CHECK(start.thumbTop == 0);
    CHECK(start.thumbHeight == Approx(20));
    CHECK(start.yOf(500) == Approx(250));
    CHECK(start.lineAt(250) == Approx(500));
    text.top = 960;
    ScrollbarLayout end(text, 500, 10);
    CHECK(end.thumbTop + end.thumbHeight == Approx(500));
    CHECK(end.scrollFor(end.thumbTop) == Approx(960));
    // Not too small to grab, and still at both ends.
    ScrollbarLayout least({.lines = 1'000'000, .visible = 40, .top = 999'999}, 500, 24);
    CHECK(least.thumbHeight == 24);
    CHECK(least.thumbTop == Approx(476));
    // One line: it can't move.
    ScrollbarLayout one({.lines = 1, .visible = 40, .top = 0}, 500, 24);
    CHECK(one.thumbHeight == 500);
    CHECK(one.scrollFor(100) == 0);
}

TEST_CASE("minimap: a line's bars")
{
    Languages languages;
    std::shared_ptr<Lexer> lexer = languages.lexerFor("a.cpp");
    auto barsOf = [&](std::string_view line, size_t columns = 100) {
        std::vector<Lexer::Token> tokens;
        lexer->read(line, Lexer::start, &tokens);
        std::vector<OverviewBar> bars;
        addBars(line, tokens, 4, columns, bars);
        return bars;
    };
    using Bars = std::vector<OverviewBar>;
    CHECK(barsOf("") == Bars{});
    CHECK(barsOf("  \t\r") == Bars{});
    CHECK(barsOf("\tif (é + 1)") == Bars{{4, 2, TextKind::Keyword},
                                         {7, 2, TextKind::Plain},
                                         {10, 1, TextKind::Plain},
                                         {12, 1, TextKind::Number},
                                         {13, 1, TextKind::Plain}});
    CHECK(barsOf("abcdef gh", 4) == Bars{{0, 4, TextKind::Plain}});
}
