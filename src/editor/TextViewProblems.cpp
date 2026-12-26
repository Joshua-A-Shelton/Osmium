// What TextView shows of the problems a language server has reported: lines
// under the text, and the message in a box (spec §8.1). Their marks beside
// the text are in TextViewOverview.cpp.

#include "editor/TextView.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <string>

namespace osmium::editor {

namespace {

// In logical pixels.
constexpr float boxWidth = 560.0f; // at most
constexpr float boxPadding = 8.0f;

constexpr size_t mostProblems = 5;  // in the box

} // namespace

render::Color TextView::colorOf(const Problem& problem) const
{
    return problem.isHint()                             ? theme.mutedText
           : problem.severity == lsp::Severity::Warning ? theme.warning
                                                        : theme.error;
}

// Those that touch the lines in view, hints first, so that errors are drawn on
// top.
void TextView::findVisibleProblems(size_t start, size_t end)
{
    visibleProblems.clear();
    if (!problems)
    {
        return;
    }
    for (const Problem& problem : problems->all())
    {
        if (problem.range.start > end)
        {
            break;
        }
        if (problem.range.end >= start)
        {
            visibleProblems.push_back(&problem);
        }
    }
    std::ranges::stable_sort(visibleProblems, std::greater(), &Problem::severity);
}

void TextView::underline(render::DrawList& list, const Problem& problem, float x0, float x1, float top, uint16_t clip)
{
    Metrics m = metrics();
    float unit = std::max(1.0f, std::round(displayScale()));
    float y = std::min(top + m.baseline + 2.0f * unit, top + m.lineHeight - 3.0f * unit);
    // No further than can be seen.
    x0 = std::max(std::round(x0), bounds().x);
    x1 = std::min(x1, textRight());
    render::Color color = colorOf(problem);
    if (problem.isHint())
    {
        for (float x = x0; x < x1; x += 4.0f * unit)
        {
            list.addRect(x, y + unit, unit, unit, color, 0, clip);
        }
        return;
    }
    // Up and down in steps of a pixel; a bit thicker, so that it's smooth.
    constexpr float heights[] = {2, 1, 0, 1};
    size_t step = 0;
    for (float x = x0; x < x1; x += unit)
    {
        list.addRect(x, y + heights[step++ % 4] * unit, unit, 1.5f * unit, color, 0, clip);
    }
}

// --- The message ------------------------------------------------------------------

void TextView::showMessageAt(size_t offset, bool byPointer)
{
    shownMessage = ShownMessage{offset, byPointer, problems->version(), state->buffer().version()};
    requestRedraw();
}

void TextView::hideMessage()
{
    if (std::exchange(shownMessage, std::nullopt))
    {
        requestRedraw();
    }
}

bool TextView::hasProblemAt(size_t offset) const
{
    return problems && std::ranges::any_of(problems->all(), [&](const Problem& p) { return p.touches(offset); });
}

void TextView::pointerRested(float x, float y)
{
    bool isOnBox = shownMessage && shownMessage->box.contains(x, y);
    if (dragUnit != DragUnit::None || overviewDrag || (shownMessage && !shownMessage->byPointer) || isOnBox ||
        showsCompletion() || isRenaming())
    {
        return;
    }
    if (std::optional<size_t> offset = nameAt(x, y))
    {
        askAbout(*offset, true);
    }
    else if (offset = characterAt(x, y); offset && hasProblemAt(*offset))
    {
        showMessageAt(*offset, true);
    }
}

// One that the pointer brought up goes once it isn't on the name or the problem
// any more, nor on the box.
void TextView::pointerMoved(float x, float y)
{
    std::optional<size_t> offset = characterAt(x, y);
    if (askedAbout && askedAbout->byPointer &&
        !(offset && *offset >= askedAbout->word.start && *offset < askedAbout->word.end))
    {
        cancelAbout();
    }
    if (shownMessage && shownMessage->byPointer && !shownMessage->box.contains(x, y))
    {
        bool isSameProblem = offset && problems && std::ranges::any_of(problems->all(), [&](const Problem& p) {
            return p.touches(*offset) && p.touches(shownMessage->offset);
        });
        bool isSameName = offset && !shownMessage->about.isEmpty() && *offset >= shownMessage->name.start &&
                          *offset < shownMessage->name.end;
        if (!isSameProblem && !isSameName)
        {
            hideMessage();
        }
    }
}

Result<void> TextView::drawMessage(render::DrawList& list)
{
    if (!shownMessage || !problems)
    {
        return {};
    }
    // It may not be so any more. (What's known about a name is, while the text
    // is the same.)
    bool hasAbout = !shownMessage->about.isEmpty();
    if ((shownMessage->problemsVersion != problems->version() && !hasAbout) ||
        shownMessage->textVersion != state->buffer().version())
    {
        shownMessage.reset();
        return {};
    }
    std::vector<const Problem*> about;
    for (const Problem& problem : problems->all())
    {
        if (problem.touches(shownMessage->offset) && about.size() < mostProblems)
        {
            about.push_back(&problem);
        }
    }
    if (about.empty() && !hasAbout)
    {
        shownMessage.reset();
        return {};
    }
    std::ranges::stable_sort(about, {}, &Problem::severity);

    float scale = displayScale();
    float padding = std::round(boxPadding * scale);
    float room = std::min(std::round(boxWidth * scale), textRight() - bounds().x - 2.0f * padding);
    float textRoom = room - 3.0f * padding - boxMarkWidth();
    if (textRoom < 4.0f * metrics().advance)
    {
        return {};
    }
    std::vector<BoxPart> parts;
    for (const Problem* problem : about)
    {
        parts.push_back(boxPart(problem->message, textRoom, false));
        parts.back().mark = colorOf(*problem);
    }
    std::ranges::move(partsOf(shownMessage->about, textRoom), std::back_inserter(parts));

    size_t offset = std::max(about.empty() ? shownMessage->name.start : about.front()->range.start,
                             state->buffer().text().lineStart(state->buffer().text().lineOf(shownMessage->offset)));
    shownMessage->box = boxPlace(boxSize(parts), offset, padding);
    uint16_t clip = list.addClip(bounds().x, bounds().y, bounds().width, bounds().height);
    return drawBox(list, shownMessage->box, parts, clip);
}

} // namespace osmium::editor
