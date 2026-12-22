#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "editor/PaneLayout.h"

#include <algorithm>
#include <random>
#include <vector>

using namespace osmium::editor;
using osmium::ui::Rect;
using Numbers = std::vector<uint64_t>;

namespace {

Rect rectOf(const PaneLayout& layout, uint64_t pane, Rect area = {0, 0, 1200, 600}, float divider = 0)
{
    for (const PaneLayout::PanePlace& place : layout.place(area, divider).panes)
    {
        if (place.pane == pane)
        {
            return place.rect;
        }
    }
    return {};
}

// The panes and dividers cover the area exactly: nothing overlaps, and
// nothing is left over.
void checkTiling(const PaneLayout& layout, Rect area, float divider)
{
    PaneLayout::Places places = layout.place(area, divider);
    std::vector<Rect> all;
    std::ranges::transform(places.panes, std::back_inserter(all), &PaneLayout::PanePlace::rect);
    std::ranges::transform(places.dividers, std::back_inserter(all), &PaneLayout::DividerPlace::rect);
    double covered = 0;
    for (size_t i = 0; i < all.size(); ++i)
    {
        covered += static_cast<double>(all[i].width) * all[i].height;
        for (size_t j = i + 1; j < all.size(); ++j)
        {
            bool apart = all[i].x + all[i].width <= all[j].x || all[j].x + all[j].width <= all[i].x ||
                         all[i].y + all[i].height <= all[j].y || all[j].y + all[j].height <= all[i].y;
            REQUIRE(apart);
        }
    }
    REQUIRE(covered == static_cast<double>(area.width) * area.height);
}

} // namespace

TEST_CASE("panes: splitting halves a pane, and the same way again adds to the row")
{
    PaneLayout layout(1);
    CHECK(rectOf(layout, 1) == Rect{0, 0, 1200, 600});
    layout.split(1, Side::Right, 2);
    CHECK(rectOf(layout, 1) == Rect{0, 0, 600, 600});
    CHECK(rectOf(layout, 2) == Rect{600, 0, 600, 600});
    layout.split(2, Side::Left, 3);
    CHECK(layout.panes() == Numbers{1, 3, 2});
    CHECK(rectOf(layout, 1).width == 600); // the others keep their size
    CHECK(rectOf(layout, 3) == Rect{600, 0, 300, 600});
    CHECK(layout.place({0, 0, 1200, 600}, 0).dividers.size() == 2);
    CHECK(layout.place({0, 0, 1200, 600}, 0).dividers[0].divider.split ==
          layout.place({0, 0, 1200, 600}, 0).dividers[1].divider.split);

    layout.split(3, Side::Down, 4);
    layout.split(4, Side::Up, 5);
    CHECK(layout.panes() == Numbers{1, 3, 5, 4, 2});
    CHECK(rectOf(layout, 5) == Rect{600, 300, 300, 150});
    layout.split(99, Side::Up, 6); // no such pane
    CHECK(layout.panes().size() == 5);
}

TEST_CASE("panes: removing one gives its space to its row or column")
{
    PaneLayout layout(1);
    layout.split(1, Side::Right, 2);
    layout.split(2, Side::Down, 3);
    layout.split(3, Side::Right, 4); // 1 | 2 over (3 | 4)
    layout.remove(2);                // the row (3 | 4) joins the outer one
    CHECK(layout.panes() == Numbers{1, 3, 4});
    CHECK(rectOf(layout, 1) == Rect{0, 0, 600, 600});
    CHECK(rectOf(layout, 3) == Rect{600, 0, 300, 600});
    CHECK(rectOf(layout, 4) == Rect{900, 0, 300, 600});
    auto dividers = layout.place({0, 0, 1200, 600}, 0).dividers;
    REQUIRE(dividers.size() == 2);
    CHECK(dividers[0].divider.split == dividers[1].divider.split);
    layout.remove(1);
    layout.remove(4);
    CHECK(rectOf(layout, 3) == Rect{0, 0, 1200, 600});
    layout.remove(3); // the only one: stays
    CHECK(layout.panes() == Numbers{3});
}

TEST_CASE("panes: neighbors are the ones that touch")
{
    // 1 over 2, beside 3 over 4, with the right side's divider higher up.
    PaneLayout layout(1);
    layout.split(1, Side::Right, 3);
    layout.split(1, Side::Down, 2);
    layout.split(3, Side::Down, 4);
    layout.moveDivider(layout.place({0, 0, 1200, 600}, 0).dividers.back().divider, 0.25);
    // Whichever order the dividers come in, one of the columns has moved.
    REQUIRE(rectOf(layout, 1).height != rectOf(layout, 3).height);
    CHECK(layout.neighbors(1, Side::Left).empty());
    CHECK(layout.neighbors(1, Side::Up).empty());
    CHECK(layout.neighbors(1, Side::Down) == Numbers{2});
    CHECK(layout.neighbors(4, Side::Up) == Numbers{3});
    CHECK(layout.neighbors(1, Side::Right).size() + layout.neighbors(2, Side::Right).size() == 3);
    CHECK(layout.neighbors(99, Side::Right).empty());
}

TEST_CASE("panes: dividers move between two panes, and even out")
{
    PaneLayout layout(1);
    layout.split(1, Side::Right, 2);
    layout.split(2, Side::Right, 3); // 1/2, 1/4, 1/4
    auto dividers = layout.place({0, 0, 1202, 600}, 1).dividers;
    REQUIRE(dividers.size() == 2);
    CHECK(dividers[1].rect == Rect{901, 0, 1, 600});
    CHECK(dividers[1].start == 601);
    CHECK(dividers[1].end == 1202);
    layout.moveDivider(dividers[1].divider, 0.75);
    CHECK(rectOf(layout, 1).width == 600);
    CHECK(rectOf(layout, 2).width == 450);
    CHECK(rectOf(layout, 3).width == 150);
    layout.evenOut(dividers[0].divider);
    for (uint64_t pane : {1, 2, 3})
    {
        CHECK(rectOf(layout, pane).width == 400);
    }
}

TEST_CASE("panes: dividers stay inside, however little room there is")
{
    PaneLayout layout(1);
    layout.split(1, Side::Right, 2);
    layout.split(2, Side::Right, 3);
    layout.split(3, Side::Right, 4);
    for (float width : {0.0f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 7.0f, 9.0f, 11.0f}) // odd ones: edges at half pixels
    {
        checkTiling(layout, {0, 0, width, 50}, 1);
        checkTiling(layout, {0, 0, width, 50}, 2);
    }
}

TEST_CASE("panes: random splits, removals and drags always tile the window")
{
    std::mt19937 random(3);
    PaneLayout layout(1);
    uint64_t last = 1;
    const Side sides[] = {Side::Left, Side::Right, Side::Up, Side::Down};
    const Side opposite[] = {Side::Right, Side::Left, Side::Down, Side::Up};
    for (int step = 0; step < 3000; ++step)
    {
        Numbers panes = layout.panes();
        uint64_t pane = panes[random() % panes.size()];
        auto dividers = layout.place({0, 0, 100, 100}, 1).dividers;
        size_t expected = panes.size();
        size_t action = random() % 5;
        if (action < 2 && panes.size() < 9)
        {
            layout.split(pane, sides[random() % 4], ++last);
            ++expected;
        }
        else if (action == 2)
        {
            layout.remove(pane);
            expected = std::max<size_t>(1, expected - 1);
        }
        else if (!dividers.empty())
        {
            auto divider = dividers[random() % dividers.size()].divider;
            action == 3 ? layout.moveDivider(divider, 0.2 + static_cast<double>(random() % 7) / 10)
                        : layout.evenOut(divider);
        }
        panes = layout.panes();
        REQUIRE(panes.size() == expected);
        REQUIRE(layout.place({0, 0, 100, 100}, 1).dividers.size() < std::max<size_t>(1, expected));
        checkTiling(layout, {10, 20, 6007, 5003}, 1);
        // Touching goes both ways.
        for (uint64_t from : panes)
        {
            for (int s = 0; s < 4; ++s)
            {
                for (uint64_t to : layout.neighbors(from, sides[s]))
                {
                    REQUIRE(std::ranges::contains(layout.neighbors(to, opposite[s]), from));
                }
            }
        }
    }
}

TEST_CASE("pane layout: the edge a point is near")
{
    osmium::ui::Rect area{100, 50, 400, 200};
    CHECK(edgeNear(area, 300, 150) == std::nullopt);
    CHECK(edgeNear(area, 110, 150) == Side::Left);
    CHECK(edgeNear(area, 490, 150) == Side::Right);
    CHECK(edgeNear(area, 300, 60) == Side::Up);
    CHECK(edgeNear(area, 300, 240) == Side::Down);
    CHECK(edgeNear(area, 110, 80) == Side::Left); // the nearer one, for the area's shape
    CHECK(edgeNear({}, 0, 0) == std::nullopt);
    // The halves meet, also with an odd size.
    using osmium::ui::Rect;
    CHECK(halfOf({10, 20, 101, 51}, Side::Left) == Rect{10, 20, 51, 51});
    CHECK(halfOf({10, 20, 101, 51}, Side::Right) == Rect{60, 20, 51, 51});
    CHECK(halfOf({10, 20, 101, 50}, Side::Down) == Rect{10, 45, 101, 25});
}
