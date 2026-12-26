// What TextView shows of what a language server knows about the code (spec
// §8.1): what a name is, names as links with Ctrl held, and the completion
// list; and the boxes over the text that these and problems are shown in.

#include "editor/TextView.h"

#include "core/Characters.h"
#include "editor/Document.h"
#include "editor/WrappedText.h"
#include "platform/Platform.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <utility>

namespace osmium::editor {

namespace {

// In logical pixels.
constexpr float boxPadding = 8.0f;
constexpr float boxFontSize = 13.0f;
constexpr float boxLineSpacing = 1.5f;
constexpr float listWidth = 560.0f; // at most
constexpr float documentationWidth = 400.0f;

constexpr size_t mostLines = 14; // of a paragraph
constexpr size_t mostRows = 10;  // of the completion list
constexpr float columnsBetween = 2.0f; // of space in a row

} // namespace

// --- Boxes ------------------------------------------------------------------------

LineMetrics TextView::boxMetrics(bool isCode) const
{
    return isCode ? metrics() : messagePainter.metrics(boxFontSize * displayScale(), boxLineSpacing);
}

float TextView::boxTextWidth(std::string_view text, bool isCode) const
{
    LineMetrics m = boxMetrics(isCode);
    return isCode ? static_cast<float>(columnsOf(text, state->buffer().tabWidth())) * m.advance
                  : messagePainter.width(text, m);
}

TextView::BoxPart TextView::boxPart(std::string_view text, float room, bool isCode) const
{
    BoxPart part;
    for (std::string& line :
         wrapped(text, room, mostLines, [&](std::string_view piece) { return boxTextWidth(piece, isCode); }))
    {
        part.lines.push_back({std::move(line), {}, isCode});
    }
    if (isCode && highlighter->language())
    {
        std::shared_ptr<Lexer> lexer = highlighter->anotherLexer();
        Lexer::State at = Lexer::start;
        std::vector<Lexer::Token> parts;
        for (BoxLine& line : part.lines)
        {
            parts.clear();
            at = lexer->read(line.text, at, &parts);
            for (const Lexer::Token& token : parts)
            {
                line.colors.push_back({token.end, theme.of(token.kind)});
            }
            line.colors.push_back({line.text.size(), theme.text});
        }
    }
    return part;
}

std::vector<TextView::BoxPart> TextView::partsOf(const HoverText& about, float room) const
{
    std::vector<BoxPart> parts;
    if (!about.declaration.empty())
    {
        parts.push_back(boxPart(about.declaration, room, true));
    }
    if (!about.more.empty())
    {
        parts.push_back(boxPart(about.more, room, false));
        for (BoxLine& line : parts.back().lines)
        {
            line.colors = {{line.text.size(), theme.mutedText}};
        }
    }
    if (!about.comment.empty())
    {
        parts.push_back(boxPart(about.comment, room, false));
    }
    return parts;
}

float TextView::boxTextOffset(const std::vector<BoxPart>& parts) const
{
    float padding = std::round(boxPadding * displayScale());
    bool isMarked = std::ranges::any_of(parts, [](const BoxPart& part) { return part.mark.has_value(); });
    return isMarked ? 2.0f * padding + boxMarkWidth() : padding;
}

float TextView::boxMarkWidth() const
{
    return std::max(2.0f, std::round(3.0f * displayScale()));
}

ui::Size TextView::boxSize(const std::vector<BoxPart>& parts) const
{
    float padding = std::round(boxPadding * displayScale());
    float width = 0;
    float height = padding;
    for (const BoxPart& part : parts)
    {
        for (const BoxLine& line : part.lines)
        {
            width = std::max(width, boxTextWidth(line.text, line.isCode));
            height += boxMetrics(line.isCode).lineHeight;
        }
        height += padding;
    }
    return {std::ceil(width) + boxTextOffset(parts) + padding, height};
}

void TextView::drawBoxFrame(render::DrawList& list, const ui::Rect& box, uint16_t clip)
{
    float edge = std::max(1.0f, std::round(displayScale()));
    uint8_t radius = static_cast<uint8_t>(std::round(4.0f * displayScale()));
    list.addRect(box.x - edge, box.y - edge, box.width + 2.0f * edge, box.height + 2.0f * edge, theme.border,
                 static_cast<uint8_t>(static_cast<float>(radius) + edge), clip);
    list.addRect(box.x, box.y, box.width, box.height, theme.popup, radius, clip);
}

Result<void> TextView::drawBox(render::DrawList& list, const ui::Rect& box, const std::vector<BoxPart>& parts,
                               uint16_t clip)
{
    drawBoxFrame(list, box, clip);
    float padding = std::round(boxPadding * displayScale());
    float x = box.x + boxTextOffset(parts);
    float y = box.y + padding;
    for (const BoxPart& part : parts)
    {
        float top = y;
        for (const BoxLine& line : part.lines)
        {
            LineMetrics m = boxMetrics(line.isCode);
            TextPainter::ColorSpan usual = {line.text.size(), theme.text};
            std::span<const TextPainter::ColorSpan> colors =
                line.colors.empty() ? std::span(&usual, 1) : std::span<const TextPainter::ColorSpan>(line.colors);
            if (Result<void> drawn = (line.isCode ? painter : messagePainter)
                                         .drawLine(list, line.text, m, state->buffer().tabWidth(), x, y + m.baseline,
                                                   box.x, box.x + box.width, colors, clip);
                !drawn)
            {
                return drawn;
            }
            y += m.lineHeight;
        }
        if (part.mark)
        {
            list.addRect(box.x + padding, top, boxMarkWidth(), y - top, *part.mark, 0, clip);
        }
        y += padding;
    }
    return {};
}

ui::Rect TextView::boxPlace(const ui::Size& size, size_t offset, float indent) const
{
    Metrics m = metrics();
    float edge = std::max(1.0f, std::round(displayScale()));
    const Buffer& buffer = state->buffer();
    double line = static_cast<double>(buffer.text().lineOf(offset));
    double column = static_cast<double>(buffer.columnOf(offset));
    float lineTop = bounds().y + static_cast<float>(line * m.lineHeight - scrollPixelsY(m));
    float x = bounds().x + textOffset(m) + static_cast<float>((column - state->scroll.column) * m.advance) - indent;
    float left = bounds().x + edge;
    x = std::round(std::clamp(x, left, std::max(left, textRight() - edge - size.width)));
    float bottom = bounds().y + bounds().height;
    float y = lineTop + m.lineHeight + 2.0f * edge;
    if (y + size.height > bottom && lineTop - bounds().y > bottom - y)
    {
        y = lineTop - size.height - 2.0f * edge;
    }
    return {x, std::round(y), size.width, size.height};
}

// --- What's known about a name ----------------------------------------------------

// Which character a point is on, rather than between which two; one past the
// line's end counts as its end.
std::optional<size_t> TextView::characterAt(float x, float y) const
{
    if (!state || !isOverText(x, y))
    {
        return std::nullopt;
    }
    Metrics m = metrics();
    double row = std::floor((y - bounds().y + scrollPixelsY(m)) / m.lineHeight);
    if (row >= static_cast<double>(state->buffer().text().lineCount()))
    {
        return std::nullopt;
    }
    double column = (x - (bounds().x + textOffset(m)) + state->scroll.column * m.advance) / m.advance;
    size_t line = static_cast<size_t>(row);
    size_t end = state->buffer().lineContentEnd(line);
    if (column < 0 || column > static_cast<double>(state->buffer().columnOf(end)) + 1.0)
    {
        return std::nullopt; // beside the text
    }
    return state->buffer().offsetAtColumn(line, std::max(0.0, column - 0.5));
}

std::optional<size_t> TextView::nameAt(float x, float y) const
{
    std::optional<size_t> offset = characterAt(x, y);
    if (!offset)
    {
        return std::nullopt;
    }
    const buffer::Rope& text = state->buffer().text();
    unsigned char byte = *offset < text.size() ? static_cast<unsigned char>(text.text(*offset, *offset + 1)[0]) : ' ';
    return byte >= 0x80 || isWordCharacter(byte) ? offset : std::nullopt;
}

void TextView::askAbout(size_t offset, bool byPointer)
{
    TextRange word = state->buffer().wordRangeAt(offset);
    if (byPointer && askedAbout && askedAbout->word == word)
    {
        return;
    }
    cancelAbout();
    if (hasProblemAt(offset))
    {
        showMessageAt(offset, byPointer);
    }
    else if (!byPointer)
    {
        hideMessage();
    }
    LanguageServers::Question question = servers.hover(
        state->buffer(), offset,
        [this, isThere = std::weak_ptr(alive), offset, byPointer,
         version = state->buffer().version()](std::optional<LanguageServers::Hover> found) {
            if (isThere.expired())
            {
                return;
            }
            askedAbout.reset();
            HoverText about = found ? readHoverText(found->text) : HoverText();
            if (state->buffer().version() != version || isRenaming())
            {
                return;
            }
            if (about.isEmpty())
            {
                tellNothingKnown(byPointer);
                return;
            }
            if (!shownMessage)
            {
                showMessageAt(offset, byPointer);
            }
            shownMessage->about = std::move(about);
            shownMessage->name = found->range;
            requestRedraw();
        });
    if (question == 0)
    {
        tellNothingKnown(byPointer);
        return;
    }
    askedAbout = AskedAbout{question, word, byPointer};
}

void TextView::tellNothingKnown(bool byPointer)
{
    if (!byPointer && !shownMessage && onTell)
    {
        onTell("There's nothing known about this", false);
    }
}

void TextView::cancelAbout()
{
    if (askedAbout)
    {
        servers.cancel(askedAbout->question);
        askedAbout.reset();
    }
}

// --- Links ------------------------------------------------------------------------

void TextView::updateLink(const platform::Event& event)
{
    bool isHeld = event.modifiers.ctrl && !event.modifiers.alt && !event.modifiers.shift;
    bool isFree = dragUnit == DragUnit::None && !overviewDrag;
    std::optional<size_t> offset = isHeld && isFree ? nameAt(event.x, event.y) : std::nullopt;
    if (!offset)
    {
        removeLink();
        return;
    }
    TextRange word = state->buffer().wordRangeAt(*offset);
    uint64_t version = state->buffer().version();
    if (link && link->word == word && link->textVersion == version)
    {
        return;
    }
    removeLink();
    link = Link{word, version, 0, false};
    link->question = servers.findDefinition(
        state->buffer(), *offset,
        [this, isThere = std::weak_ptr(alive)](const std::vector<LanguageServers::Definition>& found) {
            if (isThere.expired() || !link)
            {
                return;
            }
            link->question = 0;
            link->leadsSomewhere = !found.empty();
            if (link->leadsSomewhere)
            {
                platform::setPointerShape(platform::PointerShape::Hand); // it's still there, or there'd be no link
                requestRedraw();
            }
        });
}

void TextView::removeLink()
{
    if (link)
    {
        servers.cancel(link->question);
        link.reset();
        requestRedraw();
    }
}

void TextView::colorLink(size_t lineStart)
{
    if (!link || !link->leadsSomewhere || link->word.start < lineStart || link->word.start >= lineStart + lineText.size())
    {
        return;
    }
    size_t from = link->word.start - lineStart;
    size_t to = std::min(link->word.end - lineStart, lineText.size());
    std::vector<TextPainter::ColorSpan> colors;
    size_t start = 0;
    for (const TextPainter::ColorSpan& span : lineColors)
    {
        if (start < from)
        {
            colors.push_back({std::min(span.end, from), span.color});
        }
        if (start < to && span.end > from)
        {
            colors.push_back({std::min(span.end, to), theme.accent});
        }
        if (span.end > to)
        {
            colors.push_back(span);
        }
        start = span.end;
    }
    lineColors = std::move(colors);
}

// --- The completion list ----------------------------------------------------------

bool TextView::showsCompletion() const
{
    return completion && completion->isOpen() && hasFocus();
}

bool TextView::runCompletionCommand(std::string_view name)
{
    if (!showsCompletion())
    {
        return false;
    }
    long page = static_cast<long>(mostRows);
    if (name == "cursor.up" || name == "cursor.down")
    {
        completion->moveSelection(name == "cursor.up" ? -1 : 1);
    }
    else if (name == "cursor.pageUp" || name == "cursor.pageDown")
    {
        completion->moveSelection(name == "cursor.pageUp" ? -page : page);
    }
    else if (name == "edit.newline" || name == "edit.tab")
    {
        completion->accept(name == "edit.tab");
        changed();
    }
    else if (name == "cursor.single")
    {
        completion->close();
    }
    else
    {
        return false;
    }
    return true;
}

bool TextView::handleCompletionMouse(const platform::Event& event)
{
    using platform::EventType;
    bool isMouse = event.type == EventType::MouseDown || event.type == EventType::MouseMoved || event.type == EventType::Wheel;
    bool isOnList = completionBox.contains(event.x, event.y);
    if (!isMouse || !showsCompletion() || dragUnit != DragUnit::None || overviewDrag ||
        !(isOnList || documentationBox.contains(event.x, event.y)))
    {
        return false;
    }
    removeLink();
    if (event.type == EventType::Wheel && isOnList && !event.modifiers.ctrl)
    {
        completionWheel += event.wheelY * 3.0f; // rows for each notch, as the text
        float whole = std::trunc(completionWheel);
        completionWheel -= whole;
        completionTop = static_cast<size_t>(std::max(0.0f, static_cast<float>(completionTop) + whole));
        requestRedraw();
    }
    else if (event.type == EventType::MouseDown && isOnList && event.button == platform::MouseButton::Left)
    {
        float row = std::floor((event.y - completionBox.y) / metrics().lineHeight);
        completion->select(completionTop + static_cast<size_t>(std::max(0.0f, row)));
        if (event.clicks == 2)
        {
            completion->accept(false);
            changed();
        }
    }
    return true;
}

Result<void> TextView::drawCompletion(render::DrawList& list)
{
    completionBox = documentationBox = {};
    Metrics m = metrics();
    float edge = std::max(1.0f, std::round(displayScale()));
    size_t start = completion->wordStart();
    double line = static_cast<double>(state->buffer().text().lineOf(start));
    float lineTop = bounds().y + static_cast<float>(line * m.lineHeight - scrollPixelsY(m));
    float bottom = bounds().y + bounds().height;
    if (lineTop + m.lineHeight <= bounds().y || lineTop >= bottom)
    {
        return {}; // it was scrolled out of sight
    }

    // As many rows as there's room for, below the line or above it.
    float room = std::max(bottom - lineTop - m.lineHeight, lineTop - bounds().y) - 3.0f * edge;
    size_t count = std::min({mostRows, completion->rowCount(), static_cast<size_t>(std::max(0.0f, room / m.lineHeight))});
    if (count == 0)
    {
        return {};
    }
    if (std::exchange(completionShown, completion->changeCount()) != completion->changeCount())
    {
        size_t selected = completion->selected();
        completionTop = std::clamp(completionTop, selected + 1 - std::min(selected + 1, count), selected);
    }
    completionTop = std::min(completionTop, completion->rowCount() - count);

    size_t tabs = state->buffer().tabWidth();
    auto widthOf = [&](std::string_view text) { return static_cast<float>(columnsOf(text, tabs)) * m.advance; };
    float space = columnsBetween * m.advance;
    float nameWidth = 0;
    float typeWidth = 0;
    float headerWidth = 0;
    for (size_t i = completionTop; i < completionTop + count; ++i)
    {
        const Suggestion& row = completion->row(i);
        nameWidth = std::max(nameWidth, widthOf(row.name) + widthOf(row.parameters));
        typeWidth = std::max(typeWidth, row.type.empty() ? 0 : widthOf(row.type) + space);
        headerWidth = std::max(headerWidth, row.header.empty() ? 0 : widthOf(row.header) + space);
    }
    float padding = std::round(m.advance);
    float most = std::min(std::round(listWidth * displayScale()), textRight() - bounds().x - 2.0f * edge);
    float width = std::min(std::ceil(nameWidth + typeWidth + headerWidth) + 2.0f * padding, most);
    ui::Rect box = boxPlace({width, static_cast<float>(count) * m.lineHeight}, start, padding);
    completionBox = box;

    uint16_t clip = list.addClip(bounds().x, bounds().y, bounds().width, bounds().height);
    drawBoxFrame(list, box, clip);
    float right = box.x + box.width - padding;
    for (size_t i = 0; i < count; ++i)
    {
        const Suggestion& row = completion->row(completionTop + i);
        float top = box.y + static_cast<float>(i) * m.lineHeight;
        if (completionTop + i == completion->selected())
        {
            list.addRect(box.x, top, box.width, m.lineHeight, theme.selection,
                         static_cast<uint8_t>(std::round(4.0f * displayScale())), clip);
        }
        // From the right, as what's there says more than the last parameters.
        float end = right;
        auto drawAtRight = [&](const std::string& text, float at) -> Result<void> {
            float x = std::round(at - widthOf(text));
            if (text.empty())
            {
                return {};
            }
            if (x < box.x + padding + widthOf(row.name) + space)
            {
                // Too long: after the parameters, as far as there's room.
                x = box.x + padding + widthOf(row.name) + widthOf(row.parameters) + space;
                uint16_t cut = list.addClip(box.x, top, std::max(0.0f, at - box.x), m.lineHeight);
                return x < at ? painter.drawLine(list, text, m, tabs, x, top + m.baseline, x, at, theme.mutedText, cut)
                              : Result<void>();
            }
            end = x - space;
            return painter.drawLine(list, text, m, tabs, x, top + m.baseline, x, right, theme.mutedText, clip);
        };
        if (Result<void> drawn = drawAtRight(row.header, right); !drawn)
        {
            return drawn;
        }
        if (Result<void> drawn = drawAtRight(row.type, right - headerWidth); !drawn)
        {
            return drawn;
        }
        std::string text = row.name + row.parameters;
        TextPainter::ColorSpan colors[] = {{row.name.size(), theme.of(row.kind)}, {text.size(), theme.text}};
        uint16_t rowClip = list.addClip(box.x, top, std::max(0.0f, end - box.x), m.lineHeight);
        if (Result<void> drawn = painter.drawLine(list, text, m, tabs, box.x + padding, top + m.baseline, box.x, end,
                                                  colors, rowClip);
            !drawn)
        {
            return drawn;
        }
    }
    return drawDocumentation(list, clip);
}

// Of the selected suggestion, beside the list if there's room.
Result<void> TextView::drawDocumentation(render::DrawList& list, uint16_t clip)
{
    const std::string& text = completion->row(completion->selected()).documentation;
    float padding = std::round(boxPadding * displayScale());
    float edge = std::max(1.0f, std::round(displayScale()));
    std::vector<BoxPart> parts;
    if (!text.empty())
    {
        parts = partsOf({.declaration = {}, .more = {}, .comment = text},
                        std::round(documentationWidth * displayScale()) - 2.0f * padding);
    }
    if (parts.empty())
    {
        return {};
    }
    ui::Size size = boxSize(parts);
    const ui::Rect& rows = completionBox;
    float gap = 3.0f * edge;
    float x = rows.x + rows.width + gap;
    if (x + size.width > textRight() - edge)
    {
        x = rows.x - gap - size.width;
    }
    if (x < bounds().x + edge)
    {
        return {};
    }
    // Level with the list, on the side of the line that it's on.
    float top = bounds().y + edge;
    bool isAbove = rows.y < caretRect().y;
    float y = isAbove ? rows.y + rows.height - size.height : rows.y;
    y = std::max(top, std::min(y, bounds().y + bounds().height - edge - size.height));
    documentationBox = {x, y, size.width, size.height};
    return drawBox(list, documentationBox, parts, clip);
}

bool TextView::refusesEdit() const
{
    if (state->buffer().isReadOnly() && onTell)
    {
        onTell("This file is read-only", true);
    }
    return state->buffer().isReadOnly();
}

} // namespace osmium::editor
