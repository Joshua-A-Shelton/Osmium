#pragma once

// Shows notifications (Notices.h) as small boxes at the bottom right of a
// window, on top of its panes. It never takes the keyboard.

#include "core/Error.h"
#include "editor/Notices.h"
#include "editor/TextPainter.h"
#include "editor/Theme.h"
#include "ui/Widget.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace osmium::editor {

// Sizes in logical units: multiplied by the display scale.
struct NoticeStyle
{
    float fontSize = 13.0f;
    float lineSpacing = 1.5f;
    float width = 380.0f;
    float padding = 10.0f;
    float margin = 12.0f; // to the window's edge, and between two
};

class NoticeView : public ui::Widget
{
public:
    // `close`: the user has seen that notice. `run`: carries out a command.
    struct Host
    {
        std::function<void(uint64_t notice)> close;
        std::function<void(const std::string& command)> run;
    };
    NoticeView(TextPainter& painter, const Theme& theme, Host host, NoticeStyle style = {});

    void setNotices(std::span<const Notice> notices);
    // The part of `area` it needs; empty if there's nothing to show.
    ui::Rect placeIn(const ui::Rect& area) const;

    Result<void> draw(render::DrawList& list) override;
    bool handleEvent(const platform::Event& event) override;
    void pointerLeft() override;

protected:
    void layout() override;
    void displayScaleChanged() override;

private:
    struct Button
    {
        ui::Rect rect;
        std::string label;
        std::string command; // empty: only closes it
        uint64_t notice;
        std::function<void()> run = {}; // instead of a command
    };
    struct Box
    {
        ui::Rect rect;
        std::vector<std::string> lines;
        bool isError;
    };
    LineMetrics metrics() const;
    float pixels(float logical) const;
    std::vector<std::string> linesOf(const Notice& notice) const;
    float heightOf(const Notice& notice, size_t lineCount) const;
    std::optional<size_t> buttonAt(float x, float y) const;

    TextPainter& painter;
    const Theme& theme;
    Host host;
    NoticeStyle style;
    std::vector<Notice> notices;
    std::vector<Box> boxes;      // where they are, as of the last layout
    std::vector<Button> buttons; // the same
    std::optional<size_t> hovered;
    std::optional<size_t> pressed;
};

} // namespace osmium::editor
