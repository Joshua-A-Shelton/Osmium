#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "render/Quad.h"

using osmium::render::DrawList;
using osmium::render::Quad;
using osmium::render::QuadKind;

TEST_CASE("round corners: the border's four corners, then four cuts at the end")
{
    DrawList list;
    list.addRect(0, 0, 200, 100, {0, 0, 0, 1});
    list.roundCorners(200, 100, 6, 1, {1, 1, 1, 1});
    REQUIRE(list.quads().size() == 9);
    CHECK(list.cutCount() == 4);
    for (size_t i = 1; i < 9; ++i)
    {
        const Quad& quad = list.quads()[i];
        CHECK(quad.kind == QuadKind::Corner);
        CHECK(quad.cornerRadius == (i < 5 ? 5 : 6));
        CHECK(quad.width == 6 * 4); // in quarter pixels
    }
    // The bottom right one: the circle's center is its top left.
    const Quad& last = list.quads()[8];
    CHECK(last.x == 194 * 4);
    CHECK(last.y == 94 * 4);
    CHECK(last.u0 == 0);
    CHECK(last.v1 == 0xFFFF);
    // The top left one: its bottom right.
    CHECK(list.quads()[5].u0 == 0xFFFF);
    CHECK(list.quads()[5].v1 == 0);

    list.clear();
    CHECK(list.cutCount() == 0);
}

TEST_CASE("round corners: none for a radius of 0, and only cuts without a border")
{
    DrawList list;
    list.roundCorners(200, 100, 0, 1, {1, 1, 1, 1});
    CHECK(list.quads().empty());
    CHECK(list.cutCount() == 0);
    list.roundCorners(200, 100, 6, 0, {1, 1, 1, 1});
    CHECK(list.quads().size() == 4);
    CHECK(list.cutCount() == 4);
}
