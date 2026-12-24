// What TextView has beside the text: the minimap and the scrollbar
// (Overview.h).

#include "editor/TextView.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <tuple>
#include <utility>

namespace osmium::editor {

namespace {

// In logical pixels.
constexpr float scrollbarSize = 10.0f;
constexpr float leastThumb = 24.0f;
constexpr float markHeight = 2.0f;
constexpr float mapLineHeight = 2.0f;
constexpr float mapColumnWidth = 1.0f;
constexpr float mapPadding = 6.0f; // on both sides

constexpr size_t mapColumns = 100;     // that are shown of a line
constexpr float leastTextColumns = 60; // without so many for the text, there's no minimap

render::Color faded(render::Color color, float opacity)
{
    color.a *= opacity;
    return color;
}

} // namespace

float TextView::scrollbarWidth() const
{
    return std::min(std::round(scrollbarSize * displayScale()), bounds().width);
}

float TextView::minimapWidth() const
{
    if (!style.minimap || !state)
    {
        return 0;
    }
    Metrics m = metrics();
    float width = std::round((static_cast<float>(mapColumns) * mapColumnWidth + 2 * mapPadding) * displayScale());
    float left = bounds().width - textOffset(m) - scrollbarWidth() - width;
    return left >= leastTextColumns * m.advance ? width : 0;
}

float TextView::textRight() const
{
    return bounds().x + bounds().width - (state ? scrollbarWidth() + minimapWidth() : 0);
}

ScrolledText TextView::scrolledText() const
{
    return {.lines = static_cast<double>(state->buffer().text().lineCount()),
            .visible = static_cast<double>(bounds().height / metrics().lineHeight),
            .top = state->scroll.line};
}

float TextView::mapStep() const
{
    return std::max(2.0f, std::round(mapLineHeight * displayScale()));
}

MinimapLayout TextView::minimapLayout() const
{
    return {scrolledText(), bounds().height, mapStep()};
}

ScrollbarLayout TextView::scrollbarLayout() const
{
    return {scrolledText(), bounds().height, std::round(leastThumb * displayScale())};
}

void TextView::drawMinimap(render::DrawList& list)
{
    float width = minimapWidth();
    if (width == 0)
    {
        return;
    }
    const buffer::Rope& rope = state->buffer().text();
    float left = textRight();
    float step = mapStep();
    float barHeight = step - std::max(1.0f, std::floor(step / 4.0f));
    float columnWidth = mapColumnWidth * displayScale();
    float textLeft = left + std::round(mapPadding * displayScale());
    float textEnd = textLeft + static_cast<float>(mapColumns) * columnWidth;
    MinimapLayout map = minimapLayout();
    uint16_t clip = list.addClip(left, bounds().y, width, bounds().height);
    list.addRect(left, bounds().y + map.frameTop, width, map.frameHeight,
                 faded(theme.selection, overviewDrag == OverviewPart::Minimap ? 0.7f : 0.4f), 0, clip);

    std::span<const Cursor> cursors = state->cursors();
    std::span<const TextRange> matches = finder ? finder->matches() : std::span<const TextRange>();
    size_t lines = rope.lineCount();
    // Whole pixels, so that all lines look the same.
    double scrolled = std::round(map.firstLine * step);
    for (size_t line = static_cast<size_t>(scrolled / step); line < lines; ++line)
    {
        float top = bounds().y + static_cast<float>(static_cast<double>(line) * step - scrolled);
        if (top >= bounds().y + bounds().height)
        {
            break;
        }
        // A character is at most 4 bytes and at least one column wide.
        size_t start = rope.lineStart(line);
        size_t contentEnd = state->buffer().lineContentEnd(line);
        size_t end = std::min(contentEnd, start + mapColumns * 4);
        lineText.clear();
        rope.appendText(start, end, lineText);

        auto addRange = [&](size_t from, size_t to, render::Color color) {
            size_t tabWidth = state->buffer().tabWidth();
            auto xOf = [&](size_t offset) {
                size_t inLine = std::clamp(offset, start, end) - start;
                size_t column = std::min(columnsOf(std::string_view(lineText).substr(0, inLine), tabWidth), mapColumns);
                return textLeft + static_cast<float>(column) * columnWidth;
            };
            float x0 = xOf(from);
            float x1 = std::max(xOf(to), x0 + 2 * columnWidth); // to be seen, however narrow
            if (x0 < textEnd)
            {
                list.addRect(x0, top, x1 - x0, step, color, 0, clip);
            }
        };
        auto cursor = std::ranges::lower_bound(cursors, start, {}, &Cursor::end);
        for (; cursor != cursors.end() && cursor->start() <= contentEnd; ++cursor)
        {
            if (cursor->hasSelection() && (cursor->end() > start || cursor->start() == start))
            {
                addRange(cursor->start(), cursor->end(), theme.selection);
            }
        }
        auto match = std::ranges::lower_bound(matches, start, {}, &TextRange::end);
        for (; match != matches.end() && match->start <= end; ++match)
        {
            if (match->end > start || match->start == start)
            {
                addRange(match->start, match->end, faded(theme.accent, 0.6f));
            }
        }

        highlighter->read(line, lineText, tokens);
        overviewBars.clear();
        addBars(lineText, tokens, state->buffer().tabWidth(), mapColumns, overviewBars);
        for (const OverviewBar& bar : overviewBars)
        {
            float x0 = textLeft + static_cast<float>(bar.column) * columnWidth;
            float x1 = std::min(textEnd, x0 + static_cast<float>(bar.width) * columnWidth);
            list.addRect(x0, top, x1 - x0, barHeight, faded(theme.of(bar.kind), 0.65f), 0, clip);
        }
    }

    // Errors and warnings, where they start.
    for (const Problem& problem : problems ? problems->all() : std::span<const Problem>())
    {
        double top = static_cast<double>(rope.lineOf(problem.range.start)) * step - scrolled;
        if (top >= static_cast<double>(bounds().height))
        {
            break;
        }
        size_t column = top >= 0 && !problem.isHint() ? state->buffer().columnOf(problem.range.start) : mapColumns;
        if (column < mapColumns)
        {
            size_t end = std::min(problem.range.end, state->buffer().lineContentEnd(rope.lineOf(problem.range.start)));
            size_t columns = std::max<size_t>(3, state->buffer().columnOf(end) - column); // to be seen, however narrow
            float x0 = textLeft + static_cast<float>(column) * columnWidth;
            float x1 = std::min(textEnd, x0 + static_cast<float>(columns) * columnWidth);
            list.addRect(x0, bounds().y + static_cast<float>(top), x1 - x0, step, faded(colorOf(problem), 0.85f), 0, clip);
        }
    }
}

void TextView::drawScrollbar(render::DrawList& list)
{
    const buffer::Rope& rope = state->buffer().text();
    float width = scrollbarWidth();
    float left = bounds().x + bounds().width - width;
    ScrollbarLayout bar = scrollbarLayout();
    uint16_t clip = list.addClip(left, bounds().y, width, bounds().height);
    if (rope.lineCount() > 1) // else there's nowhere to go
    {
        bool isLit = overviewDrag == OverviewPart::Scrollbar || overviewHover == OverviewPart::Scrollbar;
        list.addRect(left, bounds().y + bar.thumbTop, width, bar.thumbHeight, faded(theme.mutedText, isLit ? 0.55f : 0.3f),
                     0, clip);
    }

    // What was found, on the left half; at most one mark for each few pixels,
    // so it doesn't matter how much there is.
    float mark = std::max(1.0f, std::round(markHeight * displayScale()));
    auto markTop = [&](size_t line) { return std::round(bar.yOf(static_cast<double>(line))); };
    std::span<const TextRange> matches = finder ? finder->matches() : std::span<const TextRange>();
    for (auto match = matches.begin(); match != matches.end();)
    {
        float y = markTop(rope.lineOf(match->start));
        list.addRect(left, bounds().y + y, std::round(width / 2.0f), mark, theme.accent, 0, clip);
        size_t next = static_cast<size_t>(std::ceil(bar.lineAt(y + mark)));
        if (next >= rope.lineCount())
        {
            break;
        }
        size_t from = std::max(rope.lineStart(next), match->start + 1);
        match = std::ranges::lower_bound(match, matches.end(), from, {}, &TextRange::start);
    }
    // Warnings and then errors, on the right half, in the same way.
    for (lsp::Severity severity : {lsp::Severity::Warning, lsp::Severity::Error})
    {
        float last = -mark;
        for (const Problem& problem : problems ? problems->all() : std::span<const Problem>())
        {
            float y = problem.severity == severity ? markTop(rope.lineOf(problem.range.start)) : last;
            if (y >= last + mark)
            {
                list.addRect(left + std::round(width / 2.0f), bounds().y + y, width - std::round(width / 2.0f), mark,
                             colorOf(problem), 0, clip);
                last = y;
            }
        }
    }
    // The cursor, all across.
    float y = markTop(rope.lineOf(state->primaryCursor().head));
    list.addRect(left, bounds().y + y, width, mark, theme.mutedText, 0, clip);
}

// --- The mouse ------------------------------------------------------------------

std::optional<TextView::OverviewPart> TextView::overviewAt(float x) const
{
    if (!state || x < textRight())
    {
        return std::nullopt;
    }
    return x < bounds().x + bounds().width - scrollbarWidth() ? OverviewPart::Minimap : OverviewPart::Scrollbar;
}

void TextView::setOverviewHover(std::optional<OverviewPart> part)
{
    if (part != overviewHover)
    {
        overviewHover = part;
        requestRedraw();
    }
}

// On the frame or the thumb, that's grabbed where it is. Anywhere else, the
// text goes there first.
void TextView::grabOverview(OverviewPart part, float y)
{
    y -= bounds().y;
    overviewDrag = part;
    auto place = [&] {
        MinimapLayout map = minimapLayout();
        ScrollbarLayout bar = scrollbarLayout();
        return part == OverviewPart::Minimap ? std::pair(map.frameTop, map.frameHeight)
                                             : std::pair(bar.thumbTop, bar.thumbHeight);
    };
    auto [top, height] = place();
    if (y < top || y >= top + height)
    {
        if (part == OverviewPart::Minimap)
        {
            state->scroll.line = minimapLayout().lineAt(y) - scrolledText().visible / 2;
        }
        else
        {
            state->scroll.line = scrollbarLayout().scrollFor(y - height / 2);
        }
        clampScroll();
        std::tie(top, height) = place();
    }
    overviewGrabbedAt = y - top;
    requestRedraw();
}

void TextView::dragOverview(float y)
{
    float top = y - bounds().y - overviewGrabbedAt;
    state->scroll.line = overviewDrag == OverviewPart::Minimap ? minimapLayout().scrollFor(top)
                                                               : scrollbarLayout().scrollFor(top);
    clampScroll();
}

} // namespace osmium::editor
