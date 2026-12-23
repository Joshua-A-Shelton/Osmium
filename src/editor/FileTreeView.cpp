#include "editor/FileTreeView.h"

#include "core/File.h"
#include "editor/Commands.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

namespace osmium::editor {

namespace {

constexpr size_t tabWidth = 4;
// In columns.
constexpr float leftPadding = 1.0f;
constexpr float indent = 1.5f;     // for each level
constexpr float arrowWidth = 2.0f; // with the gap after it

constexpr std::string_view noFolder = "Ctrl+K Ctrl+O to open a folder";

} // namespace

FileTreeView::FileTreeView(TextPainter& textPainter, const Theme& colors, project::Project& shownProject,
                           FileTreeStyle treeStyle)
    : painter(textPainter), theme(colors), project(shownProject), style(treeStyle)
{
}

void FileTreeView::displayScaleChanged()
{
    painter.preloadAscii(metrics().pixelSize);
}

std::string_view FileTreeView::keyContext() const
{
    return field ? namingContext : treeContext;
}

void FileTreeView::focusGained()
{
    if (onFocused)
    {
        onFocused();
    }
}

// --- Layout -----------------------------------------------------------------------

LineMetrics FileTreeView::metrics() const
{
    return painter.metrics(style.fontSize * displayScale(), style.lineSpacing);
}

double FileTreeView::visibleRows() const
{
    return static_cast<double>(bounds().height / metrics().lineHeight);
}

double FileTreeView::scroll() const
{
    const project::FileTree& files = *project.tree();
    double last = std::max(0.0, static_cast<double>(files.rows().size()) - visibleRows());
    return std::clamp(files.scroll, 0.0, last);
}

ui::Rect FileTreeView::rowRect(size_t row) const
{
    // The offset is worked out as a double: a row may be millions of pixels
    // down.
    float height = metrics().lineHeight;
    double top = std::round((static_cast<double>(row) - scroll()) * static_cast<double>(height));
    return {bounds().x, bounds().y + static_cast<float>(top), bounds().width, height};
}

std::optional<size_t> FileTreeView::rowAt(float x, float y) const
{
    if (!project.tree() || !bounds().contains(x, y))
    {
        return std::nullopt;
    }
    double row = std::floor(static_cast<double>((y - bounds().y) / metrics().lineHeight) + scroll());
    return row < static_cast<double>(project.tree()->rows().size()) ? std::optional(static_cast<size_t>(row))
                                                                    : std::nullopt;
}

float FileTreeView::arrowX(const project::FileTree::Row& row) const
{
    return std::round(bounds().x + (leftPadding + indent * static_cast<float>(row.depth)) * metrics().advance);
}

void FileTreeView::revealSelected()
{
    double selected = static_cast<double>(project.tree()->selected());
    double lowest = std::max(0.0, selected + 1.0 - visibleRows());
    project.tree()->scroll = std::max(lowest, std::min(scroll(), selected));
    requestRedraw();
}

void FileTreeView::layout()
{
    const project::FileTree* files = project.tree();
    if (files && files->reveal)
    {
        project.tree()->reveal = false;
        revealSelected();
    }
    if (!field)
    {
        return;
    }
    auto row = std::ranges::find(files->rows(), fieldFor, &project::FileTree::Row::node);
    ui::Rect area = rowRect(static_cast<size_t>(row - files->rows().begin()));
    // Its text begins where the name does. If the row is only partly in view
    // it's hidden, as it would cover what's around the panel.
    float advance = metrics().advance;
    float left = arrowX(*row) + (arrowWidth - 1.0f) * advance;
    bool inView = area.y >= bounds().y && area.y + area.height <= bounds().y + bounds().height;
    float width = std::max(0.0f, area.x + area.width - left - std::round(advance / 2.0f));
    place(*field, inView ? ui::Rect{left, area.y, width, area.height} : ui::Rect{});
}

// --- Naming -----------------------------------------------------------------------

void FileTreeView::projectChanged()
{
    requestLayout();
    const project::FileTree::Node* named = project.tree() ? project.tree()->named() : nullptr;
    if (named == fieldFor)
    {
        return;
    }
    if (field)
    {
        remove(*std::exchange(field, nullptr));
    }
    fieldFor = named;
    if (named)
    {
        std::string name = pathText(named->name);
        TextFieldStyle fieldStyle = {.fontSize = style.fontSize, .lineSpacing = style.lineSpacing};
        field = &add(std::make_unique<TextField>(painter, theme, named->isFolder ? "New folder" : "New file", fieldStyle,
                                                 name));
        // Mostly the extension stays as it is.
        size_t stem = named->isFolder ? name.size() : pathText(named->name.stem()).size();
        field->select(0, stem);
        field->setOnChanged([this] {
            if (onFieldEdited)
            {
                onFieldEdited();
            }
        });
        field->setOnError([this](const Error& error) {
            if (onError)
            {
                onError(error);
            }
        });
    }
    if (onFieldShown)
    {
        onFieldShown();
    }
}

void FileTreeView::leaveNaming()
{
    if (field)
    {
        project.leaveNaming(field->text());
    }
}

// --- Input ------------------------------------------------------------------------

void FileTreeView::open(size_t row)
{
    const project::FileTree& files = *project.tree();
    const project::FileTree::Node& node = *files.rows()[row].node;
    if (node.isFolder)
    {
        project.toggle(row);
    }
    else if (onOpenFile)
    {
        onOpenFile(files.pathOf(node));
    }
}

bool FileTreeView::runCommand(std::string_view name)
{
    if (name == "naming.accept" || name == "naming.cancel")
    {
        if (field)
        {
            name == "naming.accept" ? project.finishNaming(field->text()) : project.stopNaming();
        }
        return true;
    }
    if (name.starts_with("files.") && project.tree())
    {
        return changeFiles(name);
    }
    if (!name.starts_with("tree."))
    {
        return false;
    }
    if (onUsed)
    {
        onUsed();
    }
    if (name == "tree.leave")
    {
        if (onLeave)
        {
            onLeave();
        }
        return true;
    }
    if (!project.tree())
    {
        return true;
    }
    if (name == "tree.open")
    {
        open(project.tree()->selected());
        return true;
    }
    long page = std::max(1L, static_cast<long>(visibleRows()) - 1);
    long all = static_cast<long>(project.tree()->rows().size());
    if (name == "tree.up" || name == "tree.down")
    {
        project.moveSelection(name == "tree.up" ? -1 : 1);
    }
    else if (name == "tree.pageUp" || name == "tree.pageDown")
    {
        project.moveSelection(name == "tree.pageUp" ? -page : page);
    }
    else if (name == "tree.first" || name == "tree.last")
    {
        project.moveSelection(name == "tree.first" ? -all : all);
    }
    else if (name == "tree.expand")
    {
        project.expandSelected();
    }
    else if (name == "tree.collapse")
    {
        project.collapseSelected();
    }
    revealSelected();
    return true;
}

bool FileTreeView::changeFiles(std::string_view name)
{
    bool isNew = name == "files.newFile" || name == "files.newFolder";
    if (!isNew && name != "files.rename" && name != "files.delete")
    {
        return false; // the app's
    }
    if (onUsed)
    {
        onUsed();
    }
    if (isNew)
    {
        project.nameNew(name == "files.newFolder");
    }
    else
    {
        name == "files.rename" ? project.renameSelected() : project.trashSelected();
    }
    return true;
}

void FileTreeView::setHover(std::optional<size_t> row)
{
    if (row != hover)
    {
        hover = row;
        requestRedraw();
    }
}

void FileTreeView::pointerLeft()
{
    setHover(std::nullopt);
}

bool FileTreeView::handleEvent(const platform::Event& event)
{
    using platform::EventType;
    switch (event.type)
    {
    case EventType::MouseDown:
    {
        if (field && field->bounds().contains(event.x, event.y))
        {
            return true; // another button than the field has a use for
        }
        if (onUsed)
        {
            onUsed();
        }
        std::optional<size_t> row = rowAt(event.x, event.y);
        if (field)
        {
            // Without the new one's, the rows are others.
            const project::FileTree::Node* node = row ? project.tree()->rows()[*row].node : nullptr;
            leaveNaming();
            auto found = std::ranges::find(project.tree()->rows(), node, &project::FileTree::Row::node);
            row = found != project.tree()->rows().end()
                      ? std::optional(static_cast<size_t>(found - project.tree()->rows().begin()))
                      : std::nullopt;
        }
        bool isRight = event.button == platform::MouseButton::Right;
        menuPressed = isRight && project.tree();
        if (isRight && !row && project.tree())
        {
            row = 0; // below the last row: the opened folder
        }
        if (!row || event.button == platform::MouseButton::Middle)
        {
            return true;
        }
        project.select(*row);
        const project::FileTree::Row& clicked = project.tree()->rows()[*row];
        float arrow = arrowX(clicked);
        bool onArrow = clicked.node->isFolder && event.x >= arrow - metrics().advance / 2.0f &&
                       event.x < arrow + arrowWidth * metrics().advance;
        // On the arrow each click counts, however fast they come.
        if (event.button == platform::MouseButton::Left && (onArrow || event.clicks == 2))
        {
            open(*row);
        }
        return true;
    }
    case EventType::MouseUp:
        // Only now, as the press gives this the focus, which the menu takes.
        if (event.button == platform::MouseButton::Right && std::exchange(menuPressed, false) && onMenu && project.tree())
        {
            onMenu(fileTreeMenu(project.tree()->selected() == 0), event.x, event.y);
        }
        return true;
    case EventType::MouseMoved:
        setHover(rowAt(event.x, event.y));
        return true;
    case EventType::Wheel:
        if (project.tree())
        {
            // Three rows a notch. Set to where it is first, as rows may have
            // gone since.
            project.tree()->scroll = scroll() + static_cast<double>(event.wheelY) * 3.0;
            project.tree()->scroll = scroll();
            setHover(std::nullopt); // another row is under the pointer now
            requestLayout();        // the name field moves along
        }
        return true;
    default:
        return false;
    }
}

// --- Drawing ----------------------------------------------------------------------

Result<void> FileTreeView::drawRow(render::DrawList& list, size_t row, uint16_t clip)
{
    LineMetrics m = metrics();
    const project::FileTree::Row& shown = project.tree()->rows()[row];
    ui::Rect area = rowRect(row);
    bool selected = row == project.tree()->selected();
    if (selected || hover == row)
    {
        // Without the focus, the selected row is marked less.
        list.addRect(area.x, area.y, area.width, area.height, selected && hasFocus() ? theme.selection : theme.hover, 0,
                     clip);
    }
    float left = area.x;
    float right = area.x + area.width;
    float x = arrowX(shown);
    float baseline = area.y + m.baseline;
    if (shown.node->isFolder)
    {
        std::string_view arrow = shown.node->expanded ? "▾" : "▸";
        if (Result<void> drawn =
                painter.drawLine(list, arrow, m, tabWidth, x, baseline, left, right, theme.mutedText, clip);
            !drawn)
        {
            return drawn;
        }
    }
    if (field && shown.node == fieldFor)
    {
        return {}; // its name is the field's
    }
    std::string name = pathText(shown.node->name);
    if (!shown.node->parent && shown.node->name.has_filename()) // the top one's is its whole path
    {
        name = pathText(shown.node->name.filename());
    }
    return painter.drawLine(list, name, m, tabWidth, x + arrowWidth * m.advance, baseline, left, right,
                            shown.node->isIgnored ? theme.mutedText : theme.text, clip);
}

Result<void> FileTreeView::draw(render::DrawList& list)
{
    const ui::Rect& area = bounds();
    uint16_t clip = list.addClip(area.x, area.y, area.width, area.height);
    LineMetrics m = metrics();
    if (!project.tree())
    {
        return painter.drawLine(list, noFolder, m, tabWidth, std::round(area.x + leftPadding * m.advance),
                                area.y + m.baseline, area.x, area.x + area.width, theme.faintText, clip);
    }
    double top = scroll();
    size_t first = static_cast<size_t>(top);
    size_t end = std::min(static_cast<size_t>(std::ceil(top + visibleRows())), project.tree()->rows().size());
    for (size_t row = first; row < end; ++row)
    {
        if (Result<void> drawn = drawRow(list, row, clip); !drawn)
        {
            return drawn;
        }
    }
    return {};
}

} // namespace osmium::editor
