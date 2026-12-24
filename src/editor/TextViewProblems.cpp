// What TextView shows of the problems a language server has reported: lines
// under the text, and the message in a box (spec §8.1). Their marks beside
// the text are in TextViewOverview.cpp.

#include "editor/TextView.h"

#include "editor/WrappedText.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace osmium::editor {

namespace {

// In logical pixels.
constexpr float boxWidth = 560.0f; // at most
constexpr float boxPadding = 8.0f;
constexpr float boxFontSize = 13.0f;
constexpr float boxLineSpacing = 1.5f;

constexpr size_t mostLines = 14;    // of a message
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
    shownMessage = ShownMessage{offset, byPointer, problems->version(), state->buffer().version(), {}};
    requestRedraw();
}

void TextView::hideMessage()
{
    if (std::exchange(shownMessage, std::nullopt))
    {
        requestRedraw();
    }
}

// The offset whose problems are under the pointer, if there are any.
std::optional<size_t> TextView::problemAt(float x, float y) const
{
    if (!state || !problems || problems->all().empty() || !isOverText(x, y))
    {
        return std::nullopt;
    }
    Metrics m = metrics();
    double row = std::floor((y - bounds().y + scrollPixelsY(m)) / m.lineHeight);
    if (row >= static_cast<double>(state->buffer().text().lineCount()))
    {
        return std::nullopt;
    }
    // Which character it's on, rather than between which two.
    double column = (x - (bounds().x + textOffset(m)) + state->scroll.column * m.advance) / m.advance;
    size_t line = static_cast<size_t>(row);
    size_t end = state->buffer().lineContentEnd(line);
    if (column < 0 || column > static_cast<double>(state->buffer().columnOf(end)) + 1.0)
    {
        return std::nullopt; // beside the text
    }
    size_t offset = state->buffer().offsetAtColumn(line, std::max(0.0, column - 0.5));
    for (const Problem& problem : problems->all())
    {
        if (problem.touches(offset))
        {
            return offset;
        }
    }
    return std::nullopt;
}

void TextView::pointerRested(float x, float y)
{
    if (dragUnit != DragUnit::None || overviewDrag || (shownMessage && !shownMessage->byPointer))
    {
        return;
    }
    if (std::optional<size_t> offset = problemAt(x, y))
    {
        showMessageAt(*offset, true);
    }
}

// One that the pointer brought up goes once it isn't on the problem any more,
// nor on the box.
void TextView::pointerMoved(float x, float y)
{
    if (shownMessage && shownMessage->byPointer && !shownMessage->box.contains(x, y))
    {
        std::optional<size_t> offset = problemAt(x, y);
        bool isSame = offset && std::ranges::any_of(problems->all(), [&](const Problem& p) {
            return p.touches(*offset) && p.touches(shownMessage->offset);
        });
        if (!isSame)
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
    if (shownMessage->problemsVersion != problems->version() || shownMessage->textVersion != state->buffer().version())
    {
        shownMessage.reset(); // it may not be so any more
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
    if (about.empty())
    {
        shownMessage.reset();
        return {};
    }
    std::ranges::stable_sort(about, {}, &Problem::severity);

    float scale = displayScale();
    LineMetrics m = messagePainter.metrics(boxFontSize * scale, boxLineSpacing);
    float padding = std::round(boxPadding * scale);
    float mark = std::max(2.0f, std::round(3.0f * scale)); // the color at the left
    float edge = std::max(1.0f, std::round(scale));
    float room = std::min(std::round(boxWidth * scale), textRight() - bounds().x - 2.0f * padding);
    float textRoom = room - 3.0f * padding - mark;
    if (textRoom < 4.0f * m.advance)
    {
        return {};
    }
    std::vector<std::vector<std::string>> texts;
    float width = 0;
    size_t lines = 0;
    for (const Problem* problem : about)
    {
        texts.push_back(wrapped(problem->message, textRoom, mostLines,
                                [&](std::string_view text) { return messagePainter.width(text, m); }));
        for (const std::string& line : texts.back())
        {
            width = std::max(width, messagePainter.width(line, m));
        }
        lines += texts.back().size();
    }
    width = std::ceil(width) + 3.0f * padding + mark;
    float height = static_cast<float>(lines) * m.lineHeight + static_cast<float>(about.size() + 1) * padding;

    // Below the line, or above it if there's more room.
    Metrics textMetrics = metrics();
    size_t offset = std::max(about.front()->range.start, state->buffer().text().lineStart(
                                                             state->buffer().text().lineOf(shownMessage->offset)));
    double line = static_cast<double>(state->buffer().text().lineOf(offset));
    float lineTop = bounds().y + static_cast<float>(line * textMetrics.lineHeight - scrollPixelsY(textMetrics));
    float x = bounds().x + textOffset(textMetrics) +
              static_cast<float>((static_cast<double>(state->buffer().columnOf(offset)) - state->scroll.column) *
                                 textMetrics.advance);
    x = std::round(std::clamp(x - padding, bounds().x + padding, std::max(bounds().x + padding, textRight() - padding - width)));
    float bottom = bounds().y + bounds().height;
    float y = lineTop + textMetrics.lineHeight + 2.0f * edge;
    if (y + height > bottom && lineTop - bounds().y > bottom - y)
    {
        y = lineTop - height - 2.0f * edge;
    }
    y = std::round(y);
    shownMessage->box = {x, y, width, height};

    uint16_t clip = list.addClip(bounds().x, bounds().y, bounds().width, bounds().height);
    uint8_t radius = static_cast<uint8_t>(std::round(4.0f * scale));
    list.addRect(x - edge, y - edge, width + 2.0f * edge, height + 2.0f * edge, theme.border,
                 static_cast<uint8_t>(radius + edge), clip);
    list.addRect(x, y, width, height, theme.popup, radius, clip);
    y += padding;
    for (size_t i = 0; i < about.size(); ++i)
    {
        float textHeight = static_cast<float>(texts[i].size()) * m.lineHeight;
        list.addRect(x + padding, y, mark, textHeight, colorOf(*about[i]), 0, clip);
        for (const std::string& text : texts[i])
        {
            if (Result<void> drawn = messagePainter.drawLine(list, text, m, 4, x + 2.0f * padding + mark,
                                                             y + m.baseline, x, x + width, theme.text, clip);
                !drawn)
            {
                return drawn;
            }
            y += m.lineHeight;
        }
        y += padding;
    }
    return {};
}

} // namespace osmium::editor
