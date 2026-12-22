#include "render/FramePacer.h"

#include <algorithm>

namespace osmium::render {

namespace {

using std::chrono::microseconds;

// A wait shorter than this found the window ready already.
constexpr microseconds realWait{200};

constexpr microseconds leastRoom{1000};
// Added when a frame misses its refresh.
constexpr microseconds moreRoom{1000};
// Taken off after this many frames in time (half a minute of steady motion
// at 60 Hz), in case the miss was a passing thing. Slowly, as finding out
// that it wasn't costs another miss.
constexpr microseconds lessRoom{250};
constexpr uint32_t framesBeforeLess = 1800;

} // namespace

FramePacer::Clock::time_point FramePacer::frameStart(Clock::time_point waitBegan, Clock::time_point waitEnded,
                                                     Duration refresh)
{
    std::optional<Clock::time_point> previous = delayedFrom;
    delayedFrom.reset();
    // Only a wait that really waited ends at a refresh. Without one, nothing
    // was drawn for a while, so there's nothing to time the frame from.
    if (refresh <= Duration::zero() || waitEnded - waitBegan < realWait)
    {
        return waitEnded;
    }

    if (previous)
    {
        // The last frame should have been shown one refresh after the one it
        // was timed from. Two means that it was started too late. More isn't
        // about timing: something held everything up.
        Duration taken = waitEnded - *previous;
        if (taken > refresh * 3 / 2 && taken < refresh * 5 / 2)
        {
            room = std::min<Duration>(room + moreRoom, std::max<Duration>(refresh, leastRoom));
            inTime = 0;
        }
        else if (taken <= refresh * 3 / 2 && ++inTime >= framesBeforeLess)
        {
            room = std::max<Duration>(room - lessRoom, leastRoom);
            inTime = 0;
        }
    }

    if (cost == Duration::zero() || margin() >= refresh)
    {
        return waitEnded; // no frame drawn yet to learn from, or no time to spare
    }
    delayedFrom = waitEnded;
    return waitEnded + refresh - margin();
}

void FramePacer::frameDrawn(Duration cpu, Duration gpu)
{
    // Up at once, down gradually: one quick frame doesn't mean that the next
    // is quick as well.
    Duration taken = cpu + gpu;
    cost = taken > cost ? taken : cost - (cost - taken) / 16;
}

} // namespace osmium::render
