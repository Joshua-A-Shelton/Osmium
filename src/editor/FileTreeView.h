#pragma once

// The file tree panel (spec §10.6): shows the project's folder, one row for
// each file and folder. Only the rows in view are drawn. What's expanded and
// selected, and how far it's scrolled, is in the project::FileTree.
//
// A click selects, a double click opens a file or expands a folder, and one
// click on a folder's arrow does too. The keys are commands ("tree.up").

#include "core/Error.h"
#include "editor/TextPainter.h"
#include "editor/Theme.h"
#include "project/Project.h"
#include "ui/Widget.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string_view>

namespace osmium::editor {

// Sizes; the colors are the Theme's.
struct FileTreeStyle
{
    float fontSize = 13.0f;   // in logical units: multiplied by the display scale
    float lineSpacing = 1.7f; // a row's height, as a multiple of the font size
};

class FileTreeView : public ui::Widget
{
public:
    FileTreeView(TextPainter& painter, const Theme& theme, project::Project& project, FileTreeStyle style = {});

    void setOnOpenFile(std::function<void(const std::filesystem::path& path)> callback)
    {
        onOpenFile = std::move(callback);
    }
    // Called when it's given the keyboard focus.
    void setOnFocused(std::function<void()> callback)
    {
        onFocused = std::move(callback);
    }
    // Called when it should give the focus back to the text.
    void setOnLeave(std::function<void()> callback)
    {
        onLeave = std::move(callback);
    }
    // Called before anything the user does here with a click or a key.
    void setOnUsed(std::function<void()> callback)
    {
        onUsed = std::move(callback);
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
    LineMetrics metrics() const;
    double visibleRows() const; // with a part of one, maybe
    double scroll() const;      // as far as there are rows for
    ui::Rect rowRect(size_t row) const;
    std::optional<size_t> rowAt(float x, float y) const;
    float arrowX(const project::FileTree::Row& row) const; // where it's drawn; the name follows
    void revealSelected();
    void open(size_t row); // a file; a folder is expanded or collapsed
    void setHover(std::optional<size_t> row);
    Result<void> drawRow(render::DrawList& list, size_t row, uint16_t clip);

    TextPainter& painter;
    const Theme& theme;
    project::Project& project;
    FileTreeStyle style;
    std::function<void(const std::filesystem::path&)> onOpenFile;
    std::function<void()> onFocused;
    std::function<void()> onLeave;
    std::function<void()> onUsed;
    std::optional<size_t> hover; // the row under the pointer
};

} // namespace osmium::editor
