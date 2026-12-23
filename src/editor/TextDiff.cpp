#include "editor/TextDiff.h"

#include <algorithm>
#include <cstdint>
#include <functional>

namespace osmium::editor {

namespace {

struct Line
{
    std::string_view text; // with its line break
    size_t hash;           // tells most different ones apart at once
    bool operator==(const Line& other) const
    {
        return hash == other.hash && text == other.text;
    }
};

std::vector<Line> linesOf(std::string_view text)
{
    std::vector<Line> lines;
    while (!text.empty())
    {
        std::string_view line = text.substr(0, text.find('\n') + 1); // npos + 1 is 0:
        line = line.empty() ? text : line;                           // the last one, without a break
        lines.push_back({line, std::hash<std::string_view>{}(line)});
        text.remove_prefix(line.size());
    }
    return lines;
}

// `oldCount` lines from `oldAt` become `newCount` from `newAt`.
struct Hunk
{
    size_t oldAt, oldCount, newAt, newCount;
};

// Myers' algorithm ("An O(ND) Difference Algorithm", 1986). Think of a grid,
// the old lines along x and the new ones along y. A step right removes a line,
// a step down adds one, and where the two lines are the same there's a free
// step diagonally. For 0, 1, 2… paid steps it works out how far along each
// diagonal (k = x - y) one can get, until that's the far corner. Then the way
// back gives the changes. Empty if it takes more than `mostSteps`.
std::vector<Hunk> compareLines(const std::vector<Line>& before, const std::vector<Line>& after, size_t mostSteps)
{
    const auto width = static_cast<int64_t>(before.size());
    const auto height = static_cast<int64_t>(after.size());
    const int64_t most = std::min(width + height, static_cast<int64_t>(mostSteps));
    std::vector<int64_t> furthest(static_cast<size_t>(2 * most + 3), 0); // x, by diagonal
    auto at = [&](int64_t k) -> int64_t& { return furthest[static_cast<size_t>(k + most + 1)]; };
    // Whether the best way to diagonal k, with this many steps, is down.
    auto goesDown = [](int64_t k, int64_t steps, auto&& x) { return k == -steps || (k != steps && x(k - 1) < x(k + 1)); };

    // For each number of steps, `furthest` from -steps to steps before it.
    std::vector<std::vector<int64_t>> trace;
    bool found = false;
    for (int64_t steps = 0; steps <= most && !found; ++steps)
    {
        trace.emplace_back(&at(-steps), &at(steps) + 1);
        for (int64_t k = -steps; k <= steps && !found; k += 2)
        {
            int64_t x = steps == 0 ? 0 : goesDown(k, steps, at) ? at(k + 1) : at(k - 1) + 1;
            while (x < width && x - k < height &&
                   before[static_cast<size_t>(x)] == after[static_cast<size_t>(x - k)])
            {
                ++x;
            }
            at(k) = x;
            found = x >= width && x - k >= height;
        }
    }
    if (!found)
    {
        return {};
    }

    std::vector<Hunk> hunks; // the last one first
    int64_t x = width;
    int64_t y = height;
    for (auto steps = static_cast<int64_t>(trace.size()) - 1; steps > 0; --steps)
    {
        auto then = [&](int64_t k) { return trace[static_cast<size_t>(steps)][static_cast<size_t>(k + steps)]; };
        int64_t k = x - y;
        bool down = goesDown(k, steps, then);
        int64_t fromX = down ? then(k + 1) : then(k - 1);
        int64_t fromY = fromX - (down ? k + 1 : k - 1);
        // The paid step, which came before the free ones.
        auto oldAt = static_cast<size_t>(fromX);
        auto newAt = static_cast<size_t>(fromY);
        size_t removed = down ? 0 : 1;
        size_t added = down ? 1 : 0;
        if (!hunks.empty() && hunks.back().oldAt == oldAt + removed && hunks.back().newAt == newAt + added)
        {
            hunks.back() = {oldAt, hunks.back().oldCount + removed, newAt, hunks.back().newCount + added};
        }
        else
        {
            hunks.push_back({oldAt, removed, newAt, added});
        }
        x = fromX;
        y = fromY;
    }
    std::ranges::reverse(hunks);
    return hunks;
}

// The bytes both start with.
size_t commonStart(std::string_view a, std::string_view b)
{
    return static_cast<size_t>(std::ranges::mismatch(a, b).in1 - a.begin());
}

size_t commonEnd(std::string_view a, std::string_view b)
{
    size_t most = std::min(a.size(), b.size());
    size_t count = 0;
    while (count < most && a[a.size() - 1 - count] == b[b.size() - 1 - count])
    {
        ++count;
    }
    return count;
}

} // namespace

std::vector<Replacement> differences(std::string_view before, std::string_view after, size_t mostChanges)
{
    if (before == after)
    {
        return {};
    }
    // Mostly it's a few lines somewhere: the same lines at the start and at
    // the end are left out first, quickly.
    size_t start = commonStart(before, after);
    start = start == 0 ? 0 : before.rfind('\n', start - 1) + 1; // npos + 1 is 0
    std::string_view oldMiddle = before.substr(start);
    std::string_view newMiddle = after.substr(start);
    size_t same = commonEnd(oldMiddle, newMiddle);
    size_t lineBreak = oldMiddle.find('\n', oldMiddle.size() - same);
    same = lineBreak == std::string_view::npos ? 0 : oldMiddle.size() - lineBreak - 1;
    oldMiddle.remove_suffix(same);
    newMiddle.remove_suffix(same);

    std::vector<Line> oldLines = linesOf(oldMiddle);
    std::vector<Line> newLines = linesOf(newMiddle);
    std::vector<Hunk> hunks = compareLines(oldLines, newLines, mostChanges);
    if (hunks.empty())
    {
        hunks.push_back({0, oldLines.size(), 0, newLines.size()});
    }

    // Where each line starts, also the one after the last.
    auto offsetsOf = [](const std::vector<Line>& lines) {
        std::vector<size_t> offsets = {0};
        for (const Line& line : lines)
        {
            offsets.push_back(offsets.back() + line.text.size());
        }
        return offsets;
    };
    std::vector<size_t> oldOffsets = offsetsOf(oldLines);
    std::vector<size_t> newOffsets = offsetsOf(newLines);
    std::vector<Replacement> replacements;
    for (const Hunk& hunk : hunks)
    {
        size_t oldStart = oldOffsets[hunk.oldAt];
        size_t newStart = newOffsets[hunk.newAt];
        replacements.push_back({start + oldStart, start + oldOffsets[hunk.oldAt + hunk.oldCount],
                                std::string(newMiddle.substr(newStart, newOffsets[hunk.newAt + hunk.newCount] - newStart))});
    }
    return replacements;
}

} // namespace osmium::editor
