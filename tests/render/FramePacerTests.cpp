#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "render/FramePacer.h"

using osmium::render::FramePacer;
using namespace std::chrono_literals;

namespace {

constexpr FramePacer::Duration refresh = 16ms;

// A screen that refreshes every 16 ms. A frame reaches it at the first
// refresh that's at least `needed` after the frame's start.
struct Screen
{
    FramePacer pacer;
    FramePacer::Clock::time_point lastShown{1h};
    FramePacer::Duration needed = 3ms;

    // Draws a frame as soon as the last one is shown, and returns how long
    // after that it was started.
    FramePacer::Duration frame()
    {
        auto start = pacer.frameStart(lastShown - 2ms, lastShown, refresh);
        FramePacer::Duration delay = start - lastShown;
        pacer.frameDrawn(1ms, 1ms);
        while (lastShown < start + needed)
        {
            lastShown += refresh;
        }
        return delay;
    }
};

} // namespace

TEST_CASE("frame pacer: starts a frame just before the refresh")
{
    Screen screen;
    CHECK(screen.frame() == 0ms); // it doesn't know yet what a frame costs
    CHECK(screen.frame() == refresh - 2ms - 1500us);
    CHECK(screen.pacer.margin() == 3500us);
}

TEST_CASE("frame pacer: no delay without something to time it from")
{
    FramePacer pacer;
    FramePacer::Clock::time_point now{1h};
    pacer.frameDrawn(1ms, 1ms);
    CHECK(pacer.frameStart(now, now + 10us, refresh) == now + 10us); // the window was ready already
    CHECK(pacer.frameStart(now - 5ms, now, 0ms) == now);             // an unknown refresh rate
    CHECK(pacer.frameStart(now - 5ms, now, refresh) > now);
    pacer.frameDrawn(12ms, 5ms); // takes longer than a refresh
    CHECK(pacer.frameStart(now - 5ms, now, refresh) == now);
}

TEST_CASE("frame pacer: leaves more room after a miss, until frames are in time")
{
    Screen screen;
    screen.needed = 6ms; // more than the 3.5 ms it starts with
    for (int i = 0; i < 20; ++i)
    {
        screen.frame();
    }
    CHECK(screen.pacer.margin() >= 6ms);
    CHECK(screen.pacer.margin() < 7ms);
    auto before = screen.lastShown;
    screen.frame();
    CHECK(screen.lastShown - before == refresh);
}

TEST_CASE("frame pacer: a long hold-up isn't a miss")
{
    Screen screen;
    screen.frame();
    screen.frame();
    screen.lastShown += refresh * 4;
    screen.frame();
    CHECK(screen.pacer.margin() == 3500us);
}

TEST_CASE("frame pacer: tries less room again after a long time without misses")
{
    Screen screen;
    for (int i = 0; i < 1803; ++i)
    {
        screen.frame();
    }
    CHECK(screen.pacer.margin() == 3250us);
    for (int i = 0; i < 10000; ++i)
    {
        screen.frame();
    }
    CHECK(screen.pacer.margin() == 3ms); // but not less than the least
}

TEST_CASE("frame pacer: one slow frame is forgotten gradually")
{
    FramePacer pacer;
    pacer.frameDrawn(8ms, 0ms);
    pacer.frameDrawn(1ms, 0ms);
    CHECK(pacer.margin() > 8ms);
    for (int i = 0; i < 200; ++i)
    {
        pacer.frameDrawn(1ms, 0ms);
    }
    CHECK(pacer.margin() < 2600us);
}
