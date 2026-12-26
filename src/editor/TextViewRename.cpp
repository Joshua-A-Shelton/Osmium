// Typing a name's new one in the text (spec §8.1). What's typed goes to the
// Rename, which has the text and the cursor follow it.

#include "editor/TextView.h"

#include "editor/LineCommands.h"

#include <algorithm>
#include <cmath>

namespace osmium::editor {

namespace {

// In logical pixels.
constexpr float boxWidth = 560.0f; // at most
constexpr float boxPadding = 8.0f;

constexpr std::string_view inCommentsCommand = "rename.inComments";

} // namespace

bool TextView::isRenaming() const
{
    return rename && state && rename->isTypingIn(*state);
}

void TextView::nameEdited()
{
    rename->edited();
    revealCaret();
}

// True if that's all there is to do. Any command that isn't about the name ends
// it, and is then carried out as usual.
bool TextView::runRenameCommand(std::string_view name)
{
    if (!isRenaming())
    {
        return false;
    }
    if (name == "edit.newline")
    {
        rename->accept();
        return true;
    }
    if (name == "cursor.single") // Escape, that is
    {
        rename->cancel();
        return true;
    }
    if (name == inCommentsCommand)
    {
        rename->toggleInComments();
        return true;
    }
    if (runLineCommand(name, rename->name(), onOneLine, onError) != LineCommandResult::Unknown)
    {
        nameEdited();
        return true;
    }
    if (name.starts_with("cursor.") || name.starts_with("select."))
    {
        return true; // there's nowhere to go
    }
    rename->cancel();
    return false;
}

// The same for the mouse.
bool TextView::handleRenameMouse(const platform::Event& event)
{
    using platform::EventType;
    if (!isRenaming())
    {
        return false;
    }
    bool isLeft = event.button == platform::MouseButton::Left;
    switch (event.type)
    {
    case EventType::MouseDown:
        if (renameBox.contains(event.x, event.y))
        {
            renameButtons.press(event);
            return true;
        }
        if (isLeft && isOverText(event.x, event.y))
        {
            // A point beside the line, or below the text, is near the name at most.
            bool isOnLine = characterAt(event.x, event.y).has_value();
            if (isOnLine && rename->click(offsetAt(event.x, event.y), event.modifiers.shift))
            {
                if (event.clicks >= 2)
                {
                    rename->name().selectAll();
                    nameEdited();
                }
                dragUnit = event.clicks >= 2 ? DragUnit::None : DragUnit::Character;
                dragButton = event.button;
                requestRedraw();
                return true;
            }
        }
        if (!overviewAt(event.x)) // that only scrolls
        {
            rename->cancel();
        }
        return false;
    case EventType::MouseMoved:
        if (renameButtons.pointerAt(event.x, event.y))
        {
            requestRedraw();
        }
        if (dragUnit == DragUnit::Character)
        {
            rename->click(offsetAt(event.x, event.y), true);
            revealCaret();
        }
        return dragUnit == DragUnit::Character;
    case EventType::MouseUp:
        if (overviewDrag)
        {
            return false;
        }
        dragUnit = event.button == dragButton ? DragUnit::None : dragUnit;
        if (renameButtons.release(event) == inCommentsCommand)
        {
            rename->toggleInComments();
        }
        return true;
    default:
        return false;
    }
}

// Below the name: why it's refused, and what else is renamed.
Result<void> TextView::drawRenameBox(render::DrawList& list)
{
    renameBox = {};
    renameButtons.clear();
    if (!isRenaming())
    {
        return {};
    }
    Metrics m = metrics();
    size_t start = rename->typedPlace().start;
    double line = static_cast<double>(state->buffer().text().lineOf(start));
    float lineTop = bounds().y + static_cast<float>(line * m.lineHeight - scrollPixelsY(m));
    if (lineTop + m.lineHeight <= bounds().y || lineTop >= bounds().y + bounds().height)
    {
        return {}; // it was scrolled out of sight
    }

    float padding = std::round(boxPadding * displayScale());
    constexpr std::string_view label = "In comments and strings";
    std::string keys = keysOf ? keysOf(inCommentsCommand) : std::string();
    LineMetrics text = boxMetrics(false);
    float buttonWidth = TextButtons::widthOf(label, messagePainter, text);
    float keysWidth = keys.empty() ? 0 : std::ceil(messagePainter.width(keys, text)) + padding;

    std::vector<BoxPart> parts;
    if (!rename->problem().empty())
    {
        float room = std::min(std::round(boxWidth * displayScale()), textRight() - bounds().x - 2.0f * padding);
        parts.push_back(boxPart(rename->problem(), std::max(room - 3.0f * padding, 4.0f * m.advance), false));
        parts.back().mark = theme.error;
    }
    ui::Size size = parts.empty() ? ui::Size{0, padding} : boxSize(parts);
    size.width = std::max(size.width, buttonWidth + keysWidth + 2.0f * padding);
    float buttonTop = size.height;
    size.height += text.lineHeight + padding;

    renameBox = boxPlace(size, start, padding);
    uint16_t clip = list.addClip(bounds().x, bounds().y, bounds().width, bounds().height);
    if (Result<void> drawn = drawBox(list, renameBox, parts, clip); !drawn)
    {
        return drawn;
    }
    float x = renameBox.x + padding;
    float y = renameBox.y + buttonTop;
    renameButtons.add(inCommentsCommand, label, {x, y, buttonWidth, text.lineHeight}, rename->isInComments());
    if (Result<void> drawn = renameButtons.draw(list, messagePainter, theme, text, displayScale(), clip); !drawn)
    {
        return drawn;
    }
    float right = renameBox.x + renameBox.width;
    return messagePainter.drawLine(list, keys, text, state->buffer().tabWidth(), x + buttonWidth + padding,
                                   y + text.baseline, x, right, theme.mutedText, clip);
}

} // namespace osmium::editor
