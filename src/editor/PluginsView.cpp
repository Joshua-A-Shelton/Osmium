#include "editor/PluginsView.h"

#include "editor/Commands.h"
#include "editor/WrappedText.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <utility>

namespace osmium::editor {

namespace {

constexpr size_t tabWidth = 4;
constexpr size_t noPlugin = SIZE_MAX;
constexpr size_t mostLines = 50; // of one text
// In columns.
constexpr float leftPadding = 1.0f;
constexpr float arrowWidth = 2.0f; // with the gap after it
constexpr float detailIndent = leftPadding + arrowWidth;
constexpr float buttonPadding = 1.0f; // on each side of its label
constexpr float buttonGap = 1.0f;

std::string_view stateText(PluginInfo::State state)
{
    switch (state)
    {
    case PluginInfo::State::New:
        return "New";
    case PluginInfo::State::Off:
        return "Off";
    case PluginInfo::State::On:
        return "On";
    case PluginInfo::State::Running:
        return "Running";
    case PluginInfo::State::Error:
        return "Error";
    }
    return {};
}

} // namespace

PluginsView::PluginsView(TextPainter& textPainter, const Theme& colors, Host viewHost, PluginsViewStyle viewStyle)
    : painter(textPainter)
    , theme(colors)
    , host(std::move(viewHost))
    , style(viewStyle)
{}

std::string_view PluginsView::keyContext() const
{
    return pluginsContext;
}

void PluginsView::focusGained()
{
    requestRedraw();
    host.focused();
}

// --- What's shown -----------------------------------------------------------------

LineMetrics PluginsView::metrics() const
{
    return painter.metrics(style.fontSize * displayScale(), style.lineSpacing);
}

void PluginsView::displayScaleChanged()
{
    painter.preloadAscii(metrics().pixelSize);
}

void PluginsView::update()
{
    LineMetrics m = metrics();
    plugins = host.list();
    lines.clear();
    buttons.clear();
    auto widthOf = [&](std::string_view label) {
        return std::round(painter.width(label, m) + 2 * buttonPadding * m.advance);
    };
    constexpr std::string_view addFolder = "Add Folder...";
    buttons.push_back(
        {noPlugin, 0, {std::string(addFolder), "plugins.addFolder"}, leftPadding * m.advance, widthOf(addFolder)});
    if (plugins.empty())
    {
        float width = bounds().width - 2 * leftPadding * m.advance;
        for (std::string& text :
             wrapped(host.whenEmpty, width, mostLines, [&](std::string_view part) { return painter.width(part, m); }))
        {
            lines.push_back({noPlugin, Look::Muted, std::move(text), leftPadding});
        }
        return;
    }
    for (size_t i = 0; i < plugins.size(); ++i)
    {
        lines.push_back({i, Look::Plugin, std::format("{} {}", plugins[i].name, plugins[i].version), leftPadding});
        if (plugins[i].folder == openFolder)
        {
            addDetails(i);
            addButtons(i);
        }
    }
}

void PluginsView::addDetails(size_t index)
{
    const PluginInfo& plugin = plugins[index];
    LineMetrics m = metrics();
    auto add = [&](const std::string& text, Look look, float indent = detailIndent) {
        float width = bounds().width - (indent + leftPadding) * m.advance;
        for (std::string& part :
             wrapped(text, width, mostLines, [&](std::string_view some) { return painter.width(some, m); }))
        {
            lines.push_back({index, look, std::move(part), indent});
        }
    };
    add(plugin.description, Look::Text);
    add(plugin.author.empty() ? "" : "By " + plugin.author, Look::Muted);
    add(host.folderText(plugin.folder), Look::Muted);
    add(plugin.inDevelopment ? "In development" : "", Look::Muted);
    add(plugin.reloadedAt.empty() ? "" : "Reloaded at " + plugin.reloadedAt, Look::Muted);
    add(plugin.problem, Look::Problem);
    for (const std::string& text : host.lostKeys(plugin))
    {
        add(text, Look::Muted);
    }
    for (const auto& [setting, value] : plugin.settings)
    {
        add(std::format("{}: {}", setting.name, value.write(false)), Look::Text);
        add(setting.description, Look::Muted, detailIndent + arrowWidth);
    }
}

void PluginsView::addButtons(size_t index)
{
    const PluginInfo& plugin = plugins[index];
    std::vector<PluginInfo::Button> all = plugin.buttons;
    all.push_back({"Open Folder", "plugins.openFolder"});
    if (!plugin.settings.empty())
    {
        all.push_back({"Settings", "plugins.settings"});
    }
    all.push_back({"Remove", "plugins.remove"});

    LineMetrics m = metrics();
    float left = detailIndent * m.advance;
    float right = bounds().width - leftPadding * m.advance;
    float x = left;
    lines.push_back({index, Look::Buttons, "", detailIndent});
    for (PluginInfo::Button& button : all)
    {
        float width = std::round(painter.width(button.label, m) + 2 * buttonPadding * m.advance);
        if (x > left && x + width > right)
        {
            x = left;
            lines.push_back({index, Look::Buttons, "", detailIndent});
        }
        buttons.push_back({index, lines.size() - 1, std::move(button), x, width});
        x += width + buttonGap * m.advance;
    }
}

// --- Commands ---------------------------------------------------------------------

size_t PluginsView::selected() const
{
    auto found = std::ranges::find(plugins, selectedFolder, &PluginInfo::folder);
    return found != plugins.end() ? static_cast<size_t>(found - plugins.begin()) : 0;
}

void PluginsView::select(size_t plugin)
{
    selectedFolder = plugins[plugin].folder;
}

void PluginsView::toggle(size_t plugin)
{
    const std::filesystem::path& folder = plugins[plugin].folder;
    openFolder = openFolder == folder ? std::filesystem::path() : folder;
    update();
}

bool PluginsView::runCommand(std::string_view name)
{
    if (name == "plugins.leave")
    {
        host.leave();
        return true;
    }
    update();
    if (name == "plugins.addFolder")
    {
        host.run(name);
        return true;
    }
    if (name == "plugins.turnOnOff" || name == "plugins.reload" || name == "plugins.openFolder" ||
        name == "plugins.settings" || name == "plugins.remove")
    {
        return runForSelected(name);
    }
    if (!name.starts_with("results."))
    {
        return false;
    }
    if (plugins.empty())
    {
        return true;
    }
    size_t now = selected();
    size_t last = plugins.size() - 1;
    size_t page = static_cast<size_t>(std::max(1.0, visibleLines() - 1));
    bool isOpen = plugins[now].folder == openFolder;
    if (name == "results.up" || name == "results.pageUp" || name == "results.first")
    {
        size_t by = name == "results.up" ? 1 : name == "results.pageUp" ? page : last;
        select(now - std::min(now, by));
    }
    else if (name == "results.down" || name == "results.pageDown" || name == "results.last")
    {
        size_t by = name == "results.down" ? 1 : name == "results.pageDown" ? page : last;
        select(std::min(last, now + by));
    }
    else if (name == "results.open" || (name == "results.expand" && !isOpen) || (name == "results.collapse" && isOpen))
    {
        select(now);
        toggle(now);
    }
    else if (name != "results.expand" && name != "results.collapse")
    {
        return false;
    }
    revealSelected();
    return true;
}

// Only what there's a button for.
bool PluginsView::runForSelected(std::string_view command)
{
    if (plugins.empty())
    {
        return true;
    }
    const PluginInfo plugin = plugins[selected()]; // a copy: the list may change
    bool isAlways = command == "plugins.openFolder" || command == "plugins.remove";
    bool isThere = command == "plugins.settings"
                       ? !plugin.settings.empty()
                       : std::ranges::contains(plugin.buttons, command, &PluginInfo::Button::command);
    if (isAlways || isThere)
    {
        host.runFor(plugin, command);
    }
    requestRedraw();
    return true;
}

void PluginsView::press(const Button& button)
{
    if (button.plugin == noPlugin)
    {
        host.run(button.does.command);
        return;
    }
    select(button.plugin);
    const PluginInfo plugin = plugins[button.plugin];
    const PluginInfo::Button does = button.does;
    does.run ? does.run() : host.runFor(plugin, does.command);
    requestRedraw();
}

// --- Lines ------------------------------------------------------------------------

double PluginsView::visibleLines() const
{
    return std::max(0.0, static_cast<double>(bounds().height / metrics().lineHeight) - 1.0); // below the button
}

double PluginsView::scroll() const
{
    return std::clamp(scrollLine, 0.0, std::max(0.0, static_cast<double>(lines.size()) - visibleLines()));
}

// Its row, and as much of what's unfolded below it as there's room for.
void PluginsView::revealSelected()
{
    size_t plugin = selected();
    double first = static_cast<double>(std::ranges::find(lines, plugin, &Line::plugin) - lines.begin());
    double end = first + static_cast<double>(std::ranges::count(lines, plugin, &Line::plugin));
    scrollLine = std::min(std::max(scroll(), end - visibleLines()), first);
    requestRedraw();
}

float PluginsView::topOf(size_t line) const
{
    LineMetrics m = metrics();
    return bounds().y + m.lineHeight +
           static_cast<float>(std::round((static_cast<double>(line) - scroll()) * m.lineHeight));
}

std::optional<size_t> PluginsView::lineAt(float x, float y) const
{
    float top = bounds().y + metrics().lineHeight;
    if (!bounds().contains(x, y) || y < top)
    {
        return std::nullopt;
    }
    size_t line = static_cast<size_t>(static_cast<double>((y - top) / metrics().lineHeight) + scroll());
    return line < lines.size() ? std::optional(line) : std::nullopt;
}

ui::Rect PluginsView::rectOf(const Button& button) const
{
    LineMetrics m = metrics();
    float top = button.plugin == noPlugin ? bounds().y : topOf(button.line);
    float gap = std::round(m.lineHeight * 0.08f); // to those in the next line
    return {std::round(bounds().x + button.x), top + gap, button.width, m.lineHeight - 2 * gap};
}

std::optional<size_t> PluginsView::buttonAt(float x, float y) const
{
    bool isInList = lineAt(x, y).has_value();
    for (size_t i = 0; i < buttons.size(); ++i)
    {
        if ((isInList || buttons[i].plugin == noPlugin) && rectOf(buttons[i]).contains(x, y))
        {
            return i;
        }
    }
    return std::nullopt;
}

// --- The mouse --------------------------------------------------------------------

void PluginsView::setHover(std::optional<size_t> line, std::optional<size_t> button)
{
    if (line != hoveredLine || button != hoveredButton)
    {
        hoveredLine = line;
        hoveredButton = button;
        requestRedraw();
    }
}

void PluginsView::pointerLeft()
{
    setHover(std::nullopt, std::nullopt);
}

bool PluginsView::handleEvent(const platform::Event& event)
{
    using platform::EventType;
    switch (event.type)
    {
    case EventType::MouseDown:
        if (event.button != platform::MouseButton::Left)
        {
            return true;
        }
        pressedButton = buttonAt(event.x, event.y);
        if (std::optional<size_t> line = lineAt(event.x, event.y);
            line && !pressedButton && lines[*line].plugin != noPlugin)
        {
            size_t plugin = lines[*line].plugin;
            select(plugin);
            if (lines[*line].look == Look::Plugin)
            {
                toggle(plugin);
                revealSelected();
            }
            requestRedraw();
        }
        return true;
    case EventType::MouseUp:
        if (std::optional<size_t> pressed = std::exchange(pressedButton, std::nullopt);
            pressed && pressed == buttonAt(event.x, event.y))
        {
            press(buttons[*pressed]);
        }
        return true;
    case EventType::MouseMoved:
        setHover(lineAt(event.x, event.y), buttonAt(event.x, event.y));
        return true;
    case EventType::Wheel:
        scrollLine = scroll() + static_cast<double>(event.wheelY) * 3.0; // lines a notch
        scrollLine = scroll();
        setHover(std::nullopt, std::nullopt);
        requestRedraw();
        return true;
    default:
        return false;
    }
}

// --- Drawing ----------------------------------------------------------------------

Result<void> PluginsView::drawPlugin(render::DrawList& list, const Line& line, float top, bool isHovered, uint16_t clip)
{
    const PluginInfo& plugin = plugins[line.plugin];
    LineMetrics m = metrics();
    const ui::Rect& area = bounds();
    bool isSelected = line.plugin == selected();
    if (isSelected || isHovered)
    {
        // Without the focus, the selected row is marked less.
        list.addRect(area.x, top, area.width, m.lineHeight, isSelected && hasFocus() ? theme.selection : theme.hover, 0,
                     clip);
    }
    std::string_view state = stateText(plugin.state);
    render::Color stateColor = plugin.state == PluginInfo::State::Error ? theme.error
                               : plugin.state == PluginInfo::State::New ? theme.accent
                                                                        : theme.mutedText;
    float right = area.x + area.width;
    float x = std::round(area.x + leftPadding * m.advance);
    float stateX = std::max(x, std::round(right - leftPadding * m.advance - painter.width(state, m)));
    float nameX = std::round(x + arrowWidth * m.advance);
    float baseline = top + m.baseline;
    std::string_view arrow = plugin.folder == openFolder ? "▾" : "▸";
    std::array<TextPainter::ColorSpan, 2> colors = {
        {{plugin.name.size(), theme.text}, {line.text.size(), theme.mutedText}}};
    Result<void> drawn = painter.drawLine(list, arrow, m, tabWidth, x, baseline, area.x, right, theme.mutedText, clip);
    if (drawn)
    {
        drawn = painter.drawLine(list, state, m, tabWidth, stateX, baseline, area.x, right, stateColor, clip);
    }
    return drawn ? painter.drawLine(list, line.text, m, tabWidth, nameX, baseline, area.x, stateX - m.advance, colors,
                                    clip)
                 : drawn;
}

Result<void> PluginsView::draw(render::DrawList& list)
{
    update();
    const ui::Rect& area = bounds();
    LineMetrics m = metrics();
    uint16_t clip = list.addClip(area.x, area.y, area.width, area.height);
    float listTop = area.y + m.lineHeight;
    uint16_t listClip = list.addClip(area.x, listTop, area.width, std::max(0.0f, area.height - m.lineHeight));
    double top = scroll();
    size_t first = static_cast<size_t>(top);
    size_t end = std::min(static_cast<size_t>(std::ceil(top + visibleLines())), lines.size());
    Result<void> drawn;
    for (size_t i = first; i < end && drawn; ++i)
    {
        const Line& line = lines[i];
        float y = topOf(i);
        if (line.look == Look::Plugin)
        {
            drawn = drawPlugin(list, line, y, hoveredLine == i, listClip);
        }
        else if (line.look != Look::Buttons)
        {
            render::Color color = line.look == Look::Problem ? theme.error
                                  : line.look == Look::Muted ? theme.mutedText
                                                             : theme.text;
            drawn = painter.drawLine(list, line.text, m, tabWidth, std::round(area.x + line.indent * m.advance),
                                     y + m.baseline, area.x, area.x + area.width, color, listClip);
        }
    }
    uint8_t radius = static_cast<uint8_t>(std::round(3.0f * displayScale()));
    for (size_t i = 0; i < buttons.size() && drawn; ++i)
    {
        const Button& button = buttons[i];
        bool isAtTop = button.plugin == noPlugin;
        if (!isAtTop && (button.line < first || button.line >= end))
        {
            continue;
        }
        ui::Rect place = rectOf(button);
        uint16_t itsClip = isAtTop ? clip : listClip;
        list.addRect(place.x, place.y, place.width, place.height, hoveredButton == i ? theme.selection : theme.hover,
                     radius, itsClip);
        float lineTop = isAtTop ? area.y : topOf(button.line);
        drawn = painter.drawLine(list, button.does.label, m, tabWidth, std::round(place.x + buttonPadding * m.advance),
                                 lineTop + m.baseline, area.x, area.x + area.width, theme.text, itsClip);
    }
    return drawn;
}

} // namespace osmium::editor
