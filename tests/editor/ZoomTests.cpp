#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "editor/Zoom.h"

using namespace osmium::editor;

TEST_CASE("zoom: in, out and back, within limits")
{
    Zoom zoom = *zoomAfter("zoom.in", {});
    CHECK(zoom == Zoom{110, 100});
    CHECK(zoomAfter("zoom.out", zoom) == Zoom{});
    zoom = *zoomAfter("zoom.textOut", zoom);
    CHECK(zoom == Zoom{110, 90});
    CHECK(zoomAfter("zoom.reset", zoom) == Zoom{});
    CHECK(!zoomAfter("scroll.up", zoom));
    for (int i = 0; i < 30; ++i)
    {
        zoom = *zoomAfter("zoom.textIn", *zoomAfter("zoom.out", zoom));
    }
    CHECK(zoom == Zoom{smallestZoom, largestZoom});
    // A size that isn't one of the steps goes to the next one.
    CHECK(zoomAfter("zoom.in", {.everything = 115}) == Zoom{120, 100});
    CHECK(zoomAfter("zoom.out", {.everything = 115}) == Zoom{110, 100});
}

TEST_CASE("zoom: the text's size, which can always be drawn")
{
    Settings settings;
    CHECK(textSize(settings, {}) == 14.0f);
    CHECK(textSize(settings, {.everything = 200, .text = 150}) == 21.0f); // the display's scale has the rest
    settings.fontSize = 72;
    CHECK(textSize(settings, {.everything = 200, .text = 300}) == 100.0f);
    settings.fontSize = 6;
    CHECK(textSize(settings, {.everything = 50, .text = 50}) == 8.0f);
}
