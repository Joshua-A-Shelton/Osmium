#pragma once

// What the main window shows while no folder and no file is open (spec
// §10.7): the folders that were open before, and commands to begin with. A
// click or Enter opens one; the arrow keys and the pointer select.

#include "core/Error.h"
#include "editor/Commands.h"
#include "editor/Menu.h"
#include "editor/TextPainter.h"
#include "editor/Theme.h"
#include "ui/Widget.h"

#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace osmium::editor {

// Sizes; the colors are the Theme's.
struct StartScreenStyle
{
    float fontSize = 14.0f; // in logical units: multiplied by the display scale
    float lineSpacing = 1.9f;
};

class StartScreen : public ui::Widget
{
public:
    static constexpr size_t mostFolders = 8;
    // The commands that it lists.
    static const Menu& commands();

    StartScreen(TextPainter& painter, const Theme& theme, StartScreenStyle style = {});

    // The latest folder first; and the commands' rows (menuRows()).
    void setContents(std::vector<std::filesystem::path> folders, std::vector<MenuRow> commands);
    void setOnFolder(std::function<void(const std::filesystem::path& folder)> callback)
    {
        onFolder = std::move(callback);
    }
    void setOnCommand(std::function<void(const std::string& command)> callback)
    {
        onCommand = std::move(callback);
    }

    Result<void> draw(render::DrawList& list) override;
    bool handleEvent(const platform::Event& event) override;
    bool runCommand(std::string_view name) override;
    std::string_view keyContext() const override
    {
        return startContext;
    }
    bool takesFocus() const override
    {
        return true;
    }

protected:
    void displayScaleChanged() override;

private:
    LineMetrics metrics() const;
    ui::Rect rowRect(size_t row) const;
    std::optional<size_t> rowAt(float x, float y) const; // that can be selected
    void select(std::optional<size_t> row);
    void open(size_t row);

    TextPainter& painter;
    const Theme& theme;
    StartScreenStyle style;
    std::vector<std::filesystem::path> folders;
    // A heading and the folders, if there are any, then the commands. A
    // folder's path is where a command's shortcut is.
    std::vector<MenuRow> rows;
    std::optional<size_t> selected;
    std::optional<size_t> pressed;
    std::function<void(const std::filesystem::path&)> onFolder;
    std::function<void(const std::string&)> onCommand;
};

} // namespace osmium::editor
