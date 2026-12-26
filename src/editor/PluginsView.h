#pragma once

// The Plugins panel (spec §9.5): a row for each plugin, with its state. One of
// them can be unfolded: then what there is to know about it follows, and its
// buttons. The keys are commands ("results." and "plugins."), and do what the
// buttons do.

#include "core/Error.h"
#include "editor/PanelWidgets.h"
#include "editor/Plugins.h"
#include "editor/TextPainter.h"
#include "editor/Theme.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace osmium::editor {

// Sizes; the colors are the Theme's.
struct PluginsViewStyle
{
    float fontSize = 13.0f;   // in logical units: multiplied by the display scale
    float lineSpacing = 1.7f; // a row's height, as a multiple of the font size
};

class PluginsView : public Panel
{
public:
    struct Host
    {
        std::function<void()> focused; // it was given the keyboard
        std::function<void()> leave;   // it should give that back to the text
        std::function<std::vector<PluginInfo>()> list;
        // Lines about the keys that the plugin didn't get.
        std::function<std::vector<std::string>(const PluginInfo&)> lostKeys;
        std::function<std::string(const std::filesystem::path&)> folderText; // as it's shown
        std::string whenEmpty;                                               // shown if there are no plugins
        // Does what isn't about one plugin ("plugins.addFolder"), or what is.
        std::function<void(std::string_view command)> run;
        std::function<void(const PluginInfo&, std::string_view command)> runFor;
    };

    PluginsView(TextPainter& painter, const Theme& theme, Host host, PluginsViewStyle style = {});

    void listChanged() // there's something new in it
    {
        requestRedraw();
    }

    Result<void> draw(render::DrawList& list) override;
    bool handleEvent(const platform::Event& event) override;
    bool runCommand(std::string_view name) override;
    std::string_view keyContext() const override;
    void pointerLeft() override;
    bool takesFocus() const override
    {
        return true;
    }
    void focusGained() override;

protected:
    void displayScaleChanged() override;

private:
    enum class Look
    {
        Plugin, // its row
        Text,
        Muted,
        Problem,
        Buttons, // room for some
    };
    struct Line
    {
        size_t plugin;
        Look look;
        std::string text;
        float indent; // in columns
    };
    struct Button
    {
        size_t plugin; // or none, for the one at the top
        size_t line;
        PluginInfo::Button does;
        float x; // from the left
        float width;
    };

    LineMetrics metrics() const;
    void update(); // the list, and its lines
    void addDetails(size_t plugin);
    void addButtons(size_t plugin);
    size_t selected() const; // 0 if it's gone
    void select(size_t plugin);
    void toggle(size_t plugin);
    bool runForSelected(std::string_view command);
    void press(const Button& button);

    double visibleLines() const;
    double scroll() const; // as far as there are lines for
    void revealSelected();
    float topOf(size_t line) const;
    std::optional<size_t> lineAt(float x, float y) const;
    ui::Rect rectOf(const Button& button) const;
    std::optional<size_t> buttonAt(float x, float y) const;
    void setHover(std::optional<size_t> line, std::optional<size_t> button);
    Result<void> drawPlugin(render::DrawList& list, const Line& line, float top, bool isHovered, uint16_t clip);

    TextPainter& painter;
    const Theme& theme;
    Host host;
    PluginsViewStyle style;
    std::vector<PluginInfo> plugins;
    std::vector<Line> lines;
    std::vector<Button> buttons;          // the first is the one at the top, above the lines
    std::filesystem::path selectedFolder; // the plugin's
    std::filesystem::path openFolder;     // the unfolded one's, or empty
    double scrollLine = 0;                // the one at the top
    std::optional<size_t> hoveredLine;
    std::optional<size_t> hoveredButton;
    std::optional<size_t> pressedButton; // it's run when released where it was pressed
};

} // namespace osmium::editor
