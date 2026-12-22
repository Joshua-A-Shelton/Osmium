#pragma once

// When to start a frame (spec §10.5). A frame takes far less time to make
// than the screen takes to refresh. Started right after a refresh, it's
// finished early and then waits for the next one, while the input it shows
// gets older. So a frame is started late instead: just in time to be ready
// for the refresh.
//
// How late is safe depends on the computer, so it's learned: from what
// recent frames cost, plus some room, which grows when a frame misses its
// refresh. If it all doesn't fit in one refresh, there's no delay.
//
// One pacer for each window. It only does the arithmetic: it's told the
// times, and whoever asks does the sleeping.

#include <chrono>
#include <cstdint>
#include <optional>

namespace osmium::render {

class FramePacer
{
public:
    using Clock = std::chrono::steady_clock;
    using Duration = Clock::duration;

    // A wait shorter than this found the window ready already.
    static constexpr std::chrono::microseconds realWait{200};

    // To be called once the window can take a new frame: the wait for it
    // began and ended at these times. Returns when to start the frame.
    // `refresh` is the time between two refreshes, zero if it isn't known.
    Clock::time_point frameStart(Clock::time_point waitBegan, Clock::time_point waitEnded, Duration refresh);

    // What a frame cost: on the CPU until it was handed over, then on the GPU.
    void frameDrawn(Duration cpu, Duration gpu);

    // When the window can be expected to take its next frame: until then,
    // there's no point in waiting for it. Nothing if it can't be told.
    std::optional<Clock::time_point> expectedReady(Duration refresh) const
    {
        return lastRefresh ? std::optional(*lastRefresh + refresh) : std::nullopt;
    }

    // How long before the refresh a frame is started.
    Duration margin() const
    {
        return cost + room;
    }

private:
    Duration cost{0};
    Duration room = std::chrono::microseconds{1500};
    // The refresh that the last delayed frame was timed from.
    std::optional<Clock::time_point> delayedFrom;
    std::optional<Clock::time_point> lastRefresh; // that the last wait ended at
    uint32_t inTime = 0; // frames since `room` last changed
};

} // namespace osmium::render
