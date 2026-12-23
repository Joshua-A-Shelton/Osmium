#include "editor/StartScreen.h"

#include "core/File.h"
#include "editor/Document.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

namespace osmium::editor {

namespace {

constexpr size_t tabWidth = 4;
constexpr float rowPadding = 1.0f; // columns, on both sides
constexpr float gap = 4.0f;        // columns between the titles and what's beside them

constexpr std::string_view startCommands[] = {"project.open", "project.new", "file.open"};
constexpr Menu startMenu = {"Start", startCommands};

} // namespace

const Menu& StartScreen::commands()
{
    return startMenu;
}

StartScreen::StartScreen(TextPainter& textPainter, const Theme& colors, StartScreenStyle startStyle)
    : painter(textPainter), theme(colors), style(startStyle)
{
}

void StartScreen::setContents(std::vector<std::filesystem::path> recent, std::vector<MenuRow> commandRows)
{
    folders = std::move(recent);
    folders.resize(std::min(folders.size(), mostFolders));
    rows.clear();
    if (!folders.empty())
    {
        rows.push_back({MenuRow::Kind::Heading, {}, "Recent folders", {}});
        for (const std::filesystem::path& folder : folders)
        {
            std::string path = pathText(folder);
            rows.push_back(
                {MenuRow::Kind::Command, {}, folder.has_filename() ? pathText(folder.filename()) : path, path});
        }
        rows.push_back({MenuRow::Kind::Line, {}, {}, {}});
    }
    std::ranges::move(commandRows, std::back_inserter(rows));
    pressed.reset();
    selected = nextCommandRow(rows, std::nullopt, true);
    requestRedraw();
}

// --- Layout -----------------------------------------------------------------------

LineMetrics StartScreen::metrics() const
{
    return painter.metrics(style.fontSize * displayScale(), style.lineSpacing);
}

void StartScreen::displayScaleChanged()
{
    painter.preloadAscii(metrics().pixelSize);
}

// In the middle, as wide as the longest row.
ui::Rect StartScreen::rowRect(size_t row) const
{
    LineMetrics m = metrics();
    size_t titles = 0;
    size_t details = 0;
    for (const MenuRow& each : rows)
    {
        titles = std::max(titles, columnsOf(each.title, tabWidth));
        details = std::max(details, columnsOf(each.keys, tabWidth));
    }
    const ui::Rect& area = bounds();
    float columns = static_cast<float>(titles + details) + gap + 2.0f * rowPadding;
    float width = std::min(std::round(columns * m.advance), area.width);
    float height = static_cast<float>(rows.size()) * m.lineHeight;
    float top = area.y + std::max(0.0f, std::round((area.height - height) / 2.0f));
    return {area.x + std::round((area.width - width) / 2.0f), top + static_cast<float>(row) * m.lineHeight, width,
            m.lineHeight};
}

std::optional<size_t> StartScreen::rowAt(float x, float y) const
{
    for (size_t row = 0; row < rows.size(); ++row)
    {
        if (rows[row].kind == MenuRow::Kind::Command && rowRect(row).contains(x, y))
        {
            return row;
        }
    }
    return std::nullopt;
}

// --- Input ------------------------------------------------------------------------

void StartScreen::select(std::optional<size_t> row)
{
    if (row && row != selected) // one stays selected, for Enter
    {
        selected = row;
        requestRedraw();
    }
}

void StartScreen::open(size_t row)
{
    // A copy, as what's called may set other rows.
    std::string command = rows[row].command;
    if (!command.empty())
    {
        onCommand(command);
        return;
    }
    std::filesystem::path folder = folders[row - 1]; // after the heading
    onFolder(folder);
}

bool StartScreen::runCommand(std::string_view name)
{
    if (name == "start.up" || name == "start.down")
    {
        select(nextCommandRow(rows, selected, name == "start.down"));
        return true;
    }
    if (name == "start.open")
    {
        if (selected)
        {
            open(*selected);
        }
        return true;
    }
    return false;
}

bool StartScreen::handleEvent(const platform::Event& event)
{
    using platform::EventType;
    using platform::MouseButton;
    switch (event.type)
    {
    case EventType::MouseMoved:
        select(rowAt(event.x, event.y));
        return true;
    case EventType::MouseDown:
        pressed = event.button == MouseButton::Left ? rowAt(event.x, event.y) : std::nullopt;
        select(pressed);
        return true;
    case EventType::MouseUp:
        if (std::optional<size_t> row = std::exchange(pressed, std::nullopt); row && rowAt(event.x, event.y) == row)
        {
            open(*row);
        }
        return true;
    default:
        return false;
    }
}

// --- Drawing ----------------------------------------------------------------------

Result<void> StartScreen::draw(render::DrawList& list)
{
    const ui::Rect& area = bounds();
    LineMetrics m = metrics();
    uint16_t clip = list.addClip(area.x, area.y, area.width, area.height);
    size_t titles = 0;
    for (const MenuRow& row : rows)
    {
        titles = std::max(titles, columnsOf(row.title, tabWidth));
    }
    for (size_t i = 0; i < rows.size(); ++i)
    {
        const MenuRow& row = rows[i];
        ui::Rect r = rowRect(i);
        if (row.kind == MenuRow::Kind::Line)
        {
            continue; // the space is enough
        }
        if (selected == i)
        {
            list.addRect(r.x, r.y, r.width, r.height, theme.selection,
                         static_cast<uint8_t>(std::round(4.0f * displayScale())), clip);
        }
        float left = std::round(r.x + rowPadding * m.advance);
        float right = r.x + r.width - rowPadding * m.advance;
        float details = std::round(left + (static_cast<float>(titles) + gap) * m.advance);
        float baseline = r.y + m.baseline;
        render::Color color = row.kind == MenuRow::Kind::Heading ? theme.faintText : theme.text;
        Result<void> drawn =
            painter.drawLine(list, row.title, m, tabWidth, left, baseline, left, right, color, clip);
        if (drawn)
        {
            drawn = painter.drawLine(list, row.keys, m, tabWidth, details, baseline, details, right, theme.mutedText,
                                     clip);
        }
        if (!drawn)
        {
            return drawn;
        }
    }
    return {};
}

} // namespace osmium::editor
