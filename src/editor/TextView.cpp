#include "editor/TextView.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace osmium::editor {

TextView::TextView(TextPainter& textPainter, TextPainter& interfacePainter, const Theme& colors,
                   LanguageServers& languageServers, TextViewStyle viewStyle)
    : painter(textPainter), messagePainter(interfacePainter), theme(colors), style(viewStyle), servers(languageServers)
{
}

void TextView::setStyle(const TextViewStyle& newStyle)
{
    style = newStyle;
    painter.preloadAscii(metrics().pixelSize);
    clampScroll(); // and draws again
}

void TextView::setTextState(TextState* newState, Highlighter* fileHighlighter, const FileProblems* fileProblems)
{
    highlighter = fileHighlighter;
    problems = fileProblems;
    if (newState && newState->reveal)
    {
        requestLayout();
    }
    bool tellsProblem = newState && std::exchange(newState->tellProblem, false);
    if (newState == state)
    {
        if (tellsProblem)
        {
            showMessageAt(state->primaryCursor().head, false);
        }
        return;
    }
    state = newState;
    shownMessage.reset();
    cancelAbout();
    removeLink();
    if (tellsProblem)
    {
        showMessageAt(state->primaryCursor().head, false);
    }
    dragUnit = DragUnit::None;
    overviewDrag.reset();
    clampScroll(); // the view may have another size than when it was last shown
}

void TextView::setMessage(std::string text)
{
    message = std::move(text);
    requestRedraw();
}

void TextView::displayScaleChanged()
{
    // The common characters at the new size, made in one go rather than a
    // few at a time as they first appear.
    painter.preloadAscii(metrics().pixelSize);
}

void TextView::layout()
{
    if (state && std::exchange(state->reveal, false))
    {
        // In the middle, unless it's in sight already.
        double line = static_cast<double>(state->buffer().text().lineOf(state->primaryCursor().head));
        double visible = static_cast<double>(bounds().height / metrics().lineHeight);
        if (line < state->scroll.line || line + 1.0 > state->scroll.line + visible)
        {
            state->scroll.line = std::max(0.0, std::floor(line - visible / 2.0));
        }
        revealCaret();
    }
    clampScroll();
}

TextView::Metrics TextView::metrics() const
{
    return painter.metrics(style.fontSize * displayScale(), style.lineSpacing);
}

float TextView::gutterWidth(const Metrics& m) const
{
    // Room for the largest line number (at least 3 digits), plus a column
    // of padding on each side.
    size_t lines = state ? state->buffer().text().lineCount() : 1;
    size_t digits = std::max<size_t>(3, std::to_string(lines).size());
    return std::round((static_cast<float>(digits) + 2.0f) * m.advance);
}

float TextView::textOffset(const Metrics& m) const
{
    return gutterWidth(m) + std::round(m.advance); // a column of space after the gutter
}

void TextView::clampScroll()
{
    requestRedraw(); // called whenever the scroll position may have changed
    if (!state)
    {
        return;
    }
    Metrics m = metrics();
    double lastLine = static_cast<double>(state->buffer().text().lineCount() - 1);
    state->scroll.line = std::clamp(state->scroll.line, 0.0, lastLine);
    // Sideways: until the widest line's end is in view, with a little room.
    float textWidth = std::max(0.0f, textRight() - bounds().x - textOffset(m));
    float visibleColumns = m.advance > 0 ? textWidth / m.advance : 0;
    double widest = static_cast<double>(state->buffer().widestLine()) + 4.0;
    state->scroll.column = std::clamp(state->scroll.column, 0.0, std::max(0.0, widest - visibleColumns));
}

void TextView::scrollByPixels(float dx, float dy)
{
    Metrics m = metrics();
    scrollBy(dy / m.lineHeight, dx / m.advance);
}

void TextView::scrollBy(double lines, double columns)
{
    if (state)
    {
        state->scroll.line += lines;
        state->scroll.column += columns;
        clampScroll();
    }
}

void TextView::scrollByWheel(float notchesX, float notchesY)
{
    float step = 3.0f * metrics().lineHeight;
    scrollByPixels(notchesX * step, notchesY * step);
}

void TextView::scrollByLines(float lines)
{
    scrollBy(lines, 0);
}

void TextView::scrollByPages(float pages)
{
    // A page is the lines in view, less one, so a line of context stays.
    float visibleLines = bounds().height / metrics().lineHeight;
    scrollBy(pages * std::max(1.0f, std::floor(visibleLines) - 1.0f), 0);
}

void TextView::scrollByColumns(float columns)
{
    scrollBy(0, columns);
}

void TextView::scrollToStart()
{
    if (state)
    {
        state->scroll = {};
        requestRedraw();
    }
}

void TextView::scrollToEnd()
{
    if (state)
    {
        // The last line at the bottom of the view, not the top.
        float visibleLines = bounds().height / metrics().lineHeight;
        state->scroll.line = static_cast<double>(state->buffer().text().lineCount()) - std::floor(visibleLines);
        state->scroll.column = 0;
        clampScroll();
    }
}

double TextView::scrollPixelsY(const Metrics& m) const
{
    return std::round(state->scroll.line * m.lineHeight);
}

size_t TextView::pageLines() const
{
    float lines = std::floor(bounds().height / metrics().lineHeight);
    return static_cast<size_t>(std::max(1.0f, lines - 1.0f)); // a line of context stays
}

void TextView::revealCaret()
{
    if (!state)
    {
        return;
    }
    Metrics m = metrics();
    size_t head = state->primaryCursor().head;
    // Of a column selection the corner, where there may be no text.
    LineColumn place = state->columnsHead().value_or(
        LineColumn{state->buffer().text().lineOf(head), state->buffer().columnOf(head)});
    double line = static_cast<double>(place.line);
    double column = static_cast<double>(place.column);
    // Room kept around the caret: a couple of lines, a few columns.
    float visibleLines = std::floor(bounds().height / m.lineHeight);
    float lineMargin = std::min(2.0f, std::max(0.0f, std::floor((visibleLines - 1.0f) / 2.0f)));
    if (line - lineMargin < state->scroll.line)
    {
        state->scroll.line = std::max(0.0, line - lineMargin);
    }
    else if (line + 1.0f + lineMargin > state->scroll.line + visibleLines)
    {
        state->scroll.line = line + 1.0f + lineMargin - visibleLines;
    }
    float visibleColumns = std::max(0.0f, (textRight() - bounds().x - textOffset(m)) / m.advance);
    float columnMargin = std::min(4.0f, std::floor(visibleColumns / 4.0f));
    if (column - columnMargin < state->scroll.column)
    {
        state->scroll.column = std::max(0.0, column - columnMargin);
    }
    else if (column + 1.0f + columnMargin > state->scroll.column + visibleColumns)
    {
        state->scroll.column = column + 1.0f + columnMargin - visibleColumns;
    }
    clampScroll();
}

LineColumn TextView::placeAt(float x, float y) const
{
    Metrics m = metrics();
    double lastLine = static_cast<double>(state->buffer().text().lineCount() - 1);
    double row = std::floor((y - bounds().y + scrollPixelsY(m)) / m.lineHeight);
    double column = (x - (bounds().x + textOffset(m)) + state->scroll.column * m.advance) / m.advance;
    // No further than the view scrolls.
    double widest = static_cast<double>(state->buffer().widestLine()) + 1.0;
    return {static_cast<size_t>(std::clamp(row, 0.0, lastLine)),
            static_cast<size_t>(std::round(std::clamp(column, 0.0, widest)))};
}

size_t TextView::offsetAt(float x, float y) const
{
    if (!state)
    {
        return 0;
    }
    Metrics m = metrics();
    double row = std::floor((y - bounds().y + scrollPixelsY(m)) / m.lineHeight);
    size_t lines = state->buffer().text().lineCount();
    if (row < 0.0)
    {
        return 0; // above the first line (dragging up past the top)
    }
    if (row >= static_cast<double>(lines))
    {
        return state->buffer().text().size();
    }
    double column = (x - (bounds().x + textOffset(m)) + state->scroll.column * m.advance) / m.advance;
    return state->buffer().offsetAtColumn(static_cast<size_t>(row), std::max(0.0, column));
}

bool TextView::isOverText(float x, float y) const
{
    return state && x >= bounds().x + gutterWidth(metrics()) && x < textRight() && y >= bounds().y &&
           y < bounds().y + bounds().height;
}

ui::Rect TextView::caretRect() const
{
    if (!state)
    {
        return {bounds().x, bounds().y, 1.0f, 1.0f};
    }
    Metrics m = metrics();
    size_t head = state->primaryCursor().head;
    double line = static_cast<double>(state->buffer().text().lineOf(head));
    double column = static_cast<double>(state->buffer().columnOf(head));
    float x = bounds().x + textOffset(m) + static_cast<float>((column - state->scroll.column) * m.advance);
    float y = bounds().y + static_cast<float>(line * m.lineHeight - scrollPixelsY(m));
    return {x, y, std::max(1.0f, std::round(style.caretWidth * displayScale())), m.lineHeight};
}

Result<void> TextView::drawText(render::DrawList& list, std::string_view text, double x, float baseline, float left,
                                float right, render::Color color, uint16_t clip)
{
    size_t tabWidth = state ? state->buffer().tabWidth() : style.tabWidth;
    return painter.drawLine(list, text, metrics(), tabWidth, x, baseline, left, right, color, clip);
}

Result<void> TextView::draw(render::DrawList& list)
{
    if (link && link->textVersion != state->buffer().version())
    {
        servers.cancel(link->question);
        link.reset(); // the name may not be there any more
    }
    Metrics m = metrics();
    float right = textRight();
    float bottom = bounds().y + bounds().height;

    if (!state)
    {
        // The message, centered.
        LineMetrics messageMetrics = messagePainter.metrics(style.fontSize * displayScale(), style.lineSpacing);
        float width = messagePainter.width(message, messageMetrics);
        float x = std::round(bounds().x + (bounds().width - width) / 2.0f);
        float y = std::round(bounds().y + (bounds().height - messageMetrics.lineHeight) / 2.0f) + messageMetrics.baseline;
        return messagePainter.drawLine(list, message, messageMetrics, style.tabWidth, x, y, bounds().x, right,
                                       theme.faintText, 0);
    }

    const buffer::Rope& rope = state->buffer().text();
    std::span<const Cursor> cursors = state->cursors();
    std::span<const TextRange> matches = finder ? finder->matches() : std::span<const TextRange>();
    float gutter = std::min(gutterWidth(m), bounds().width); // a pane can be narrower
    list.addRect(bounds().x, bounds().y, gutter, bounds().height, theme.gutter);
    float textLeft = bounds().x + textOffset(m);
    uint16_t gutterClip = list.addClip(bounds().x, bounds().y, gutter, bounds().height);
    uint16_t textClip = list.addClip(bounds().x + gutter, bounds().y, std::max(0.0f, right - bounds().x - gutter),
                                     bounds().height);

    // Each line is read from its start up to the last visible column, and
    // no further: a character is at most 4 bytes and at least one column
    // wide. So a very long line (a minified file) costs no more than a
    // short one near its start, but the cost grows as the view scrolls
    // right along it: columns don't map simply to bytes (tabs, multi-byte
    // and invalid characters), so there's no jumping to the left column.
    // On a 1 MB one-line file: 0.03 ms of layout at the start, 0.5 ms at
    // column 100,000, 2.4 ms at 900,000. A per-line column-to-byte index
    // would fix that (spec §7: known limits).
    double scrollX = state->scroll.column * m.advance;
    size_t lastColumn = static_cast<size_t>(std::ceil(state->scroll.column + (right - textLeft) / m.advance)) + 1;
    size_t byteLimit = (lastColumn + 1) * 4;

    // Whole pixels vertically: coverage glyphs are made for whole-pixel
    // baselines, so the scroll offset is rounded, not the glyphs.
    double scrollY = scrollPixelsY(m);
    float caretWidth = std::max(1.0f, std::round(style.caretWidth * displayScale()));
    float thinnest = 2.0f * caretWidth; // match
    auto columnX = [&](size_t offset) {
        double column = static_cast<double>(state->buffer().columnOf(offset));
        return static_cast<float>(textLeft - scrollX + column * m.advance);
    };
    size_t firstLine = static_cast<size_t>(scrollY / m.lineHeight);
    size_t lastLine = std::min(rope.lineCount() - 1, firstLine + static_cast<size_t>(bounds().height / m.lineHeight) + 1);
    findVisibleProblems(rope.lineStart(std::min(firstLine, rope.lineCount() - 1)), rope.lineEnd(lastLine));
    for (size_t line = firstLine; line < rope.lineCount(); ++line)
    {
        float top = bounds().y + static_cast<float>(static_cast<double>(line) * m.lineHeight - scrollY);
        if (top >= bottom)
        {
            break;
        }
        float baseline = top + m.baseline;

        std::string number = std::to_string(line + 1);
        float numberX = bounds().x + gutter - (static_cast<float>(number.size()) + 1.0f) * m.advance;
        if (Result<void> drawn = drawText(list, number, numberX, baseline, bounds().x, bounds().x + gutter,
                                          theme.faintText, gutterClip);
            !drawn)
        {
            return drawn;
        }

        size_t start = rope.lineStart(line);
        size_t contentEnd = state->buffer().lineContentEnd(line);
        size_t breakEnd = line + 1 < rope.lineCount() ? rope.lineStart(line + 1) : rope.size();

        // What was found, and before that, the part of the text it's
        // limited to: from its edge to the end of the line.
        if (finder && finder->limit() && finder->limit()->start < breakEnd && finder->limit()->end > start)
        {
            float x0 = columnX(std::clamp(finder->limit()->start, start, contentEnd));
            float x1 = finder->limit()->end > contentEnd ? right : columnX(finder->limit()->end);
            list.addRect(x0, top, x1 - x0, m.lineHeight, theme.hover, 0, textClip);
        }
        auto match = std::ranges::lower_bound(matches, start, {}, &TextRange::end);
        for (; match != matches.end() && match->start <= contentEnd; ++match)
        {
            if (match->end == start && match->start < start)
            {
                continue; // it ends with the line before
            }
            float x0 = columnX(std::max(match->start, start));
            if (x0 >= right)
            {
                break;
            }
            // One without any width, such as an empty line, is still to be seen.
            float x1 = std::max(columnX(std::min(match->end, contentEnd)), x0 + thinnest);
            list.addRect(x0, top, x1 - x0, m.lineHeight, theme.match, 0, textClip);
        }

        // The other places of a name that's typed.
        std::span<const TextRange> renamed = isRenaming() ? rename->places() : std::span<const TextRange>();
        for (auto place = std::ranges::lower_bound(renamed, start, {}, &TextRange::start);
             place != renamed.end() && place->start <= contentEnd; ++place)
        {
            if (*place != rename->typedPlace())
            {
                float x0 = columnX(place->start);
                list.addRect(x0, top, std::max(columnX(place->end) - x0, thinnest), m.lineHeight, theme.match, 0, textClip);
            }
        }

        // The bracket at the cursor and its other one, or it alone in another
        // color if there's none.
        const BracketMatcher::Match* pair = brackets && brackets->match() ? &*brackets->match() : nullptr;
        for (std::optional<size_t> bracket : {pair ? std::optional(pair->offset) : std::nullopt,
                                              pair ? pair->partner : std::nullopt})
        {
            if (bracket && *bracket >= start && *bracket < contentEnd)
            {
                float x0 = columnX(*bracket);
                render::Color color = pair->isKnown && !pair->partner ? theme.error : theme.mutedText;
                float edge = std::max(1.0f, std::round(displayScale()));
                list.addRect(x0, top, m.advance, m.lineHeight, color, 0, textClip);
                list.addRect(x0 + edge, top + edge, m.advance - 2 * edge, m.lineHeight - 2 * edge, theme.background, 0,
                             textClip);
            }
        }

        // Selections, behind the text. Cursors are sorted and apart, so the
        // ones touching this line are found by a binary search.
        auto first = std::lower_bound(cursors.begin(), cursors.end(), start,
                                      [](const Cursor& c, size_t offset) { return c.end() < offset; });
        for (auto c = first; c != cursors.end() && c->start() <= breakEnd; ++c)
        {
            size_t from = std::max(c->start(), start);
            size_t to = std::min(c->end(), contentEnd);
            if (!c->hasSelection() || c->end() <= start || from > contentEnd)
            {
                continue;
            }
            float x0 = columnX(from);
            float x1 = columnX(to);
            if (c->end() > contentEnd)
            {
                x1 += m.advance; // the line break is selected: show a column for it
            }
            list.addRect(x0, top, x1 - x0, m.lineHeight, theme.selection, 0, textClip);
        }

        size_t end = std::min(rope.lineEnd(line), start + byteLimit);
        lineText.clear();
        rope.appendText(start, end, lineText);
        highlighter->read(line, lineText, tokens);
        lineColors.clear();
        for (const Lexer::Token& token : tokens)
        {
            lineColors.push_back({token.end, theme.of(token.kind)});
        }
        lineColors.push_back({lineText.size(), theme.text}); // what wasn't looked at
        colorLink(start);
        if (Result<void> drawn = painter.drawLine(list, lineText, m, state->buffer().tabWidth(), textLeft - scrollX,
                                                  baseline, textLeft, right, lineColors, textClip);
            !drawn)
        {
            return drawn;
        }

        if (link && link->leadsSomewhere && link->word.start < contentEnd && link->word.end > start)
        {
            float x0 = columnX(std::max(link->word.start, start));
            float x1 = columnX(std::min(link->word.end, contentEnd));
            float thickness = std::max(1.0f, std::round(displayScale()));
            list.addRect(x0, baseline + 2.0f * thickness, x1 - x0, thickness, theme.accent, 0, textClip);
        }

        for (const Problem* problem : visibleProblems)
        {
            if (problem->range.start > contentEnd || problem->range.end < start ||
                (problem->range.end == start && problem->range.start < start))
            {
                continue;
            }
            // Of a further line not what it's indented by.
            size_t from = std::max(problem->range.start, start);
            if (problem->range.start < start)
            {
                from += std::min(lineText.find_first_not_of(" \t"), lineText.size());
            }
            float x0 = columnX(std::min(from, contentEnd));
            float x1 = x0 < right ? columnX(std::min(problem->range.end, contentEnd)) : x0;
            if (from <= problem->range.end && x0 < right) // one without any width is still to be seen
            {
                underline(list, *problem, x0, std::max(x1, x0 + m.advance), top, textClip);
            }
        }

        // The one that is.
        if (isRenaming() && rename->typedPlace().start >= start && rename->typedPlace().start <= contentEnd)
        {
            float edge = std::max(1.0f, std::round(displayScale()));
            float x0 = std::round(columnX(rename->typedPlace().start)) - edge;
            float x1 = std::round(columnX(rename->typedPlace().end)) + edge;
            list.addRect(x0, top, x1 - x0, edge, theme.accent, 0, textClip);
            list.addRect(x0, top + m.lineHeight - edge, x1 - x0, edge, theme.accent, 0, textClip);
            list.addRect(x0, top, edge, m.lineHeight, theme.accent, 0, textClip);
            list.addRect(x1 - edge, top, edge, m.lineHeight, theme.accent, 0, textClip);
        }

        // Carets, on top.
        if (caretVisible && hasFocus())
        {
            for (auto c = first; c != cursors.end() && c->head <= contentEnd; ++c)
            {
                if (c->head >= start)
                {
                    list.addRect(std::round(columnX(c->head)), top, caretWidth, m.lineHeight, theme.caret, 0, textClip);
                }
            }
        }
    }
    drawMinimap(list);
    drawScrollbar(list);
    if (showsCompletion())
    {
        return drawCompletion(list);
    }
    completionBox = documentationBox = {};
    return isRenaming() ? drawRenameBox(list) : drawMessage(list);
}

} // namespace osmium::editor
