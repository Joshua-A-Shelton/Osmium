#include "editor/Picker.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

namespace osmium::editor {

namespace {

constexpr size_t tabWidth = 4;
// In columns.
constexpr float rowPadding = 1.0f; // on both sides
constexpr float detailGap = 2.0f;  // after the title

} // namespace

Picker::Picker(TextPainter& textPainter, const Theme& colors, std::shared_ptr<PickerList> shownList,
               std::string_view command, PickerStyle pickerStyle)
    : painter(textPainter), theme(colors), style(pickerStyle), list(std::move(shownList)), showCommand(command),
      textField(&add(std::make_unique<TextField>(textPainter, colors, std::string(list->prompt()))))
{
    textField->setOnChanged([this] { fieldChanged(); });
    list->setOnChanged([this] { listChanged(); });
}

Picker::~Picker()
{
    list->setOnChanged({});
}

void Picker::fieldChanged()
{
    if (std::string typed = textField->text(); typed != query) // not just the caret
    {
        query = std::move(typed);
        pickWhenReady = false;
        list->setQuery(query);
        firstRow = 0;
        listChanged();
    }
    if (onFieldChanged)
    {
        onFieldChanged();
    }
}

void Picker::listChanged()
{
    hover.reset();
    pressed.reset(); // the rows are others now
    requestLayout(); // it's as tall as its rows
    if (pickWhenReady && list->isReady())
    {
        pickSelected(); // last, as this is gone then
    }
}

LineMetrics Picker::metrics() const
{
    return painter.metrics(style.fontSize * displayScale(), style.lineSpacing);
}

float Picker::padding() const
{
    return std::round(style.padding * displayScale());
}

void Picker::displayScaleChanged()
{
    painter.preloadAscii(metrics().pixelSize);
}

// --- Layout -----------------------------------------------------------------------

ui::Rect Picker::overlayRect(const ui::Rect& window) const
{
    float scale = displayScale();
    float width = std::round(std::min(style.width * scale, window.width - 2.0f * padding()));
    float top = std::round(std::min(style.top * scale, window.height * 0.1f));
    // As tall as its rows, or one for the text without any, up to the
    // limit and what the window has room for.
    float rowHeight = metrics().lineHeight;
    float fixed = 3.0f * padding() + textField->naturalSize().height;
    float room = std::max(1.0f, std::floor((window.height - top - padding() - fixed) / rowHeight));
    size_t rows = std::clamp<size_t>(list->rows().size(), 1, style.maxRows);
    float height = fixed + std::min(static_cast<float>(rows), room) * rowHeight;
    return {std::round(window.x + (window.width - width) / 2.0f), window.y + top, width, height};
}

void Picker::layout()
{
    float inset = padding();
    place(*textField,
          {bounds().x + inset, bounds().y + inset, bounds().width - 2.0f * inset, textField->naturalSize().height});
    revealSelected();
}

size_t Picker::visibleRows() const
{
    float height = bounds().height - 3.0f * padding() - textField->bounds().height;
    return static_cast<size_t>(std::max(1.0f, std::round(height / metrics().lineHeight)));
}

ui::Rect Picker::rowRect(size_t row) const
{
    float height = metrics().lineHeight;
    float top = bounds().y + 2.0f * padding() + textField->bounds().height;
    return {bounds().x + padding(), top + (static_cast<float>(row) - static_cast<float>(firstRow)) * height,
            bounds().width - 2.0f * padding(), height};
}

std::optional<size_t> Picker::rowAt(float x, float y) const
{
    size_t end = std::min(firstRow + visibleRows(), list->rows().size());
    for (size_t row = firstRow; row < end; ++row)
    {
        if (rowRect(row).contains(x, y))
        {
            return row;
        }
    }
    return std::nullopt;
}

void Picker::revealSelected()
{
    size_t visible = visibleRows();
    size_t rows = list->rows().size();
    size_t selected = list->selected();
    firstRow = std::clamp(firstRow, selected + 1 > visible ? selected + 1 - visible : 0, selected);
    firstRow = std::min(firstRow, rows > visible ? rows - visible : 0);
}

// --- Input ------------------------------------------------------------------------

void Picker::close(std::string choice)
{
    if (onClose)
    {
        onClose(std::move(choice));
    }
}

// The rows may still be those for what was typed before: then it's done once
// the right ones are there.
void Picker::pickSelected()
{
    pickWhenReady = !list->isReady();
    if (!pickWhenReady && !list->rows().empty())
    {
        close(list->rows()[list->selected()].choice);
    }
}

bool Picker::pressedOutside()
{
    close("");
    return true; // the click only closes it
}

void Picker::move(long rows)
{
    pickWhenReady = false;
    list->moveSelection(rows);
    revealSelected();
    requestRedraw();
}

bool Picker::runCommand(std::string_view name)
{
    long page = std::max(1L, static_cast<long>(visibleRows()) - 1);
    if (name == "palette.run")
    {
        pickSelected();
    }
    else if (name == "palette.close" || name == showCommand)
    {
        close("");
    }
    else if (name == "palette.up" || name == "palette.down")
    {
        move(name == "palette.up" ? -1 : 1);
    }
    else if (name == "palette.pageUp" || name == "palette.pageDown")
    {
        move(name == "palette.pageUp" ? -page : page);
    }
    else
    {
        return false;
    }
    return true;
}

void Picker::setHover(std::optional<size_t> row)
{
    if (row != hover)
    {
        hover = row;
        requestRedraw();
    }
}

void Picker::pointerLeft()
{
    setHover(std::nullopt);
}

bool Picker::handleEvent(const platform::Event& event)
{
    using platform::EventType;
    using platform::MouseButton;
    switch (event.type)
    {
    case EventType::MouseDown:
        pressed = event.button == MouseButton::Left ? rowAt(event.x, event.y) : std::nullopt;
        return true;
    case EventType::MouseUp:
    {
        std::optional<size_t> released = std::exchange(pressed, std::nullopt);
        if (released && rowAt(event.x, event.y) == released)
        {
            close(list->rows()[*released].choice);
        }
        return true;
    }
    case EventType::MouseMoved:
        setHover(rowAt(event.x, event.y));
        return true;
    case EventType::Wheel:
    {
        // Three rows a notch, whole rows at a time.
        wheelRows += event.wheelY * 3.0f;
        float whole = std::trunc(wheelRows);
        wheelRows -= whole;
        size_t rows = list->rows().size();
        long last = rows > visibleRows() ? static_cast<long>(rows - visibleRows()) : 0;
        firstRow = static_cast<size_t>(std::clamp(static_cast<long>(firstRow) + static_cast<long>(whole), 0L, last));
        setHover(std::nullopt); // another row is under the pointer now
        requestRedraw();
        return true;
    }
    default:
        return false;
    }
}

// --- Drawing ----------------------------------------------------------------------

Result<float> Picker::drawMatched(render::DrawList& drawList, std::string_view text, std::span<const size_t> matched,
                                  float x, float baseline, float right, render::Color color, uint16_t clip)
{
    // In runs of matched and other characters.
    LineMetrics m = metrics();
    size_t column = 0;
    size_t next = 0; // into `matched`
    for (size_t start = 0; start < text.size();)
    {
        bool isMatched = next < matched.size() && matched[next] == start;
        size_t end = start;
        while (end < text.size() && (next < matched.size() && matched[next] == end) == isMatched)
        {
            next += isMatched ? 1 : 0;
            ++end;
        }
        std::string_view run = text.substr(start, end - start);
        if (Result<void> drawn =
                painter.drawLine(drawList, run, m, tabWidth, x + static_cast<float>(column) * m.advance, baseline, x,
                                 right, isMatched ? theme.accent : color, clip);
            !drawn)
        {
            return std::unexpected(drawn.error());
        }
        column += columnsOf(run, tabWidth);
        start = end;
    }
    return x + static_cast<float>(column) * m.advance;
}

Result<void> Picker::drawRow(render::DrawList& drawList, size_t row, uint16_t clip)
{
    LineMetrics m = metrics();
    const PickerRow& shown = list->rows()[row];
    ui::Rect area = rowRect(row);
    bool selected = row == list->selected();
    if (selected || hover == row)
    {
        drawList.addRect(area.x, area.y, area.width, area.height, selected ? theme.selection : theme.hover,
                         static_cast<uint8_t>(std::round(3.0f * displayScale())), clip);
    }
    float left = std::round(area.x + rowPadding * m.advance);
    float right = area.x + area.width - rowPadding * m.advance;
    float baseline = area.y + m.baseline;
    if (!shown.keys.empty())
    {
        float keysX = std::round(right - static_cast<float>(columnsOf(shown.keys, tabWidth)) * m.advance);
        if (Result<void> drawn = painter.drawLine(drawList, shown.keys, m, tabWidth, keysX, baseline, left, right,
                                                  theme.mutedText, clip);
            !drawn)
        {
            return drawn;
        }
        right = keysX - m.advance;
    }
    Result<float> end = drawMatched(drawList, shown.title, shown.titleMatches, left, baseline, right, theme.text, clip);
    if (end && !shown.detail.empty())
    {
        end = drawMatched(drawList, shown.detail, shown.detailMatches, *end + detailGap * m.advance, baseline, right,
                          theme.mutedText, clip);
    }
    return end ? Result<void>() : std::unexpected(end.error());
}

Result<void> Picker::draw(render::DrawList& drawList)
{
    const ui::Rect& area = bounds();
    float border = std::max(1.0f, std::round(displayScale()));
    uint8_t radius = static_cast<uint8_t>(std::round(6.0f * displayScale()));
    drawList.addRect(area.x - border, area.y - border, area.width + 2.0f * border, area.height + 2.0f * border,
                 theme.border, static_cast<uint8_t>(radius + border));
    drawList.addRect(area.x, area.y, area.width, area.height, theme.popup, radius);
    uint16_t clip = drawList.addClip(area.x, area.y, area.width, area.height);

    if (list->rows().empty())
    {
        LineMetrics m = metrics();
        ui::Rect row = rowRect(0);
        return painter.drawLine(drawList, list->emptyText(), m, tabWidth, std::round(row.x + rowPadding * m.advance),
                                row.y + m.baseline, row.x, row.x + row.width, theme.mutedText, clip);
    }
    size_t end = std::min(firstRow + visibleRows(), list->rows().size());
    for (size_t row = firstRow; row < end; ++row)
    {
        if (Result<void> drawn = drawRow(drawList, row, clip); !drawn)
        {
            return drawn;
        }
    }
    return {};
}

} // namespace osmium::editor
