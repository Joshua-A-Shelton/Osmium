#include "app/AppWindow.h"

#include "core/File.h"
#include "editor/Commands.h"
#include "editor/PaletteList.h"
#include "editor/TabDrag.h"
#include "ui/Box.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace osmium::app {

namespace {

using namespace std::chrono_literals;

constexpr std::string_view openHint = "Ctrl+O to open a file, Ctrl+K Ctrl+O to open a folder";

// That a window is made with, in logical pixels, whatever was saved.
constexpr int smallestWidth = 320;
constexpr int smallestHeight = 240;

// The caret's blink (spec §13, M2: it blinks whenever the window has focus).
constexpr std::chrono::milliseconds blinkInterval = 530ms;
// The pointer rests once it hasn't moved for this long.
constexpr std::chrono::milliseconds restsAfter = 400ms;

// Waiting for a window to take a frame holds up everything else, so it's
// done a little at a time, and starts only shortly before it should be ready.
constexpr std::chrono::milliseconds longestWait = 4ms;
constexpr std::chrono::milliseconds waitAhead = 2ms;
// One that isn't ready for this long is probably hidden without us knowing:
// asked less often, so the others aren't slowed down.
constexpr std::chrono::milliseconds patience = 50ms;
constexpr std::chrono::milliseconds retryDelay = 10ms;

// How long to go on drawing after input that changed something, even if
// nothing else does. Windows shows the first frame after a pause a refresh
// late, so without this each key typed would be (spec §10.5).
#if defined(_WIN32)
constexpr std::chrono::milliseconds drawOnAfterInput = 500ms;
#else
constexpr std::chrono::milliseconds drawOnAfterInput = 0ms;
#endif

bool isUserInput(platform::EventType type)
{
    using platform::EventType;
    switch (type)
    {
    case EventType::KeyDown:
    case EventType::TextInput:
    case EventType::MouseDown:
    case EventType::MouseUp:
    case EventType::MouseMoved:
    case EventType::Wheel:
        return true;
    default:
        return false;
    }
}

} // namespace

// --- Making one -------------------------------------------------------------------

Result<std::unique_ptr<AppWindow>> AppWindow::create(Shared& shared, uint64_t number)
{
    platform::WindowDesc desc = {.title = "Osmium", .ownTitleBar = shared.userFiles.settings().ownTitleBar,
                                 .transparent = true};
    if (number != shared.workspace.mainWindow())
    {
        desc.width = 960;
        desc.height = 720;
        desc.atPointer = std::exchange(shared.tornOff, std::nullopt) == number;
    }
    // As it was the last time.
    if (editor::WindowSize size = shared.workspace.findWindow(number)->size; size.width > 0 && size.height > 0)
    {
        desc.width = std::max(size.width, smallestWidth);
        desc.height = std::max(size.height, smallestHeight);
        desc.maximized = size.maximized;
    }
    Result<platform::Window> window = platform::Window::create(desc);
    if (!window)
    {
        return std::unexpected(window.error());
    }
    Result<platform::NativeWindowHandle> handle = window->nativeHandle();
    if (!handle)
    {
        return std::unexpected(handle.error());
    }
    Result<std::unique_ptr<render::WindowRenderer>> windowRenderer =
        render::WindowRenderer::create(shared.renderer, *handle, window->pixelSize());
    if (!windowRenderer)
    {
        return std::unexpected(windowRenderer.error());
    }
    std::unique_ptr<AppWindow> made(new AppWindow(shared, number, std::move(*window), std::move(*windowRenderer)));
    made->normalSize = {static_cast<uint32_t>(desc.width), static_cast<uint32_t>(desc.height)};
    return made;
}

AppWindow::AppWindow(Shared& sharedParts, uint64_t number, platform::Window window,
                     std::unique_ptr<render::WindowRenderer> renderer)
    : shared(sharedParts)
    , ownNumber(number)
    , systemWindow(std::move(window))
    , windowRenderer(std::move(renderer))
    , tree(makeWidgets(), systemWindow.displayScale())
    , focused(isMain())
{
    panes->setOnChanged([this] { shared.changed(); });
    panes->setOnError(
        [this](const Error& error) { shared.workspace.files().showMessage(sentence(error.message), true); });
    panes->setOnZoom([this](float notches) { zoomByWheel(notches); });
    titleBar->setMenuShown(isMain());
    titleBar->menuBar().setOnOpen([this](size_t index) { openMenu(index); });
    titleBar->setOnButton([this](editor::WindowButton button) {
        switch (button)
        {
        case editor::WindowButton::Minimize:
            systemWindow.minimize();
            break;
        case editor::WindowButton::Maximize:
            systemWindow.toggleMaximized();
            break;
        case editor::WindowButton::Close:
            runCommand("window.close");
            break;
        }
    });
    titleBar->setOnSystemMenu([this](float x, float y) { systemWindow.showSystemMenu(x, y); });
    // While a popup is up, a click on the title bar only closes it.
    systemWindow.setMoveArea([this](float x, float y) { return !tree.hasOverlays() && titleBar->isMoveArea(x, y); });
    titleBar->setDropTarget(panes);
    tree.setOnDropOutside([this](const ui::Drag& drag) {
        if (drag.kind() == editor::TabDrag::dragKind)
        {
            editor::Workspace& workspace = shared.workspace;
            workspace.moveTabToNewWindow(static_cast<const editor::TabDrag&>(drag).tab.id);
            shared.tornOff = workspace.focusedWindow();
        }
    });
    if (shared.dragLeaves)
    {
        // The only tab of a document window is dragged with its window.
        tree.setOnDragLeaves([this](std::unique_ptr<ui::Drag> drag) { shared.dragLeaves(*this, std::move(drag)); },
                             [this](const ui::Drag& drag) {
                                 const editor::Workspace& workspace = shared.workspace;
                                 return drag.kind() == editor::TabDrag::dragKind && !isMain() &&
                                        workspace.layout(ownNumber).panes().size() == 1 &&
                                        workspace.focusedPane(ownNumber).tabs.size() == 1;
                             });
    }
    systemWindow.startTextInput();
    applySettings();
}

// The title bar, the panes, and the status line along the bottom.
std::unique_ptr<ui::Widget> AppWindow::makeWidgets()
{
    const editor::Theme& theme = shared.userFiles.theme();
    auto frame = std::make_unique<editor::WindowFrame>(theme);
    windowFrame = frame.get();
    auto column = std::make_unique<ui::Box>(ui::Direction::Column);
    titleBar = &column->add(std::make_unique<editor::TitleBar>(shared.painter, theme, shared.buttonImages));
    titleBar->setLength(ui::Length::natural());
    body = &column->add(std::make_unique<ui::Box>(ui::Direction::Column));
    panes = &body->add(
        std::make_unique<editor::PaneArea>(shared.painter, shared.textPainter, theme, shared.workspace, shared.panels, shared.finding,
                                           editor::PaneArea::Code{
                                               .servers = shared.servers,
                                               .goToDefinition = shared.goToDefinition,
                                               .rename = shared.rename,
                                               .keysOf =
                                                   [this](std::string_view command) {
                                                       constexpr std::string_view contexts[] = {editor::editorContext};
                                                       return ui::keysText(
                                                           shared.userFiles.keymap().keysFor(command, contexts));
                                                   },
                                               .startRename = shared.startRename,
                                           },
                                           ownNumber, std::string(openHint)));
    auto startScreen = std::make_unique<editor::StartScreen>(shared.painter, theme);
    start = startScreen.get();
    start->setOnFolder([this](const std::filesystem::path& folder) {
        shared.openFolder(folder);
        listStart(); // if that folder is gone, it isn't listed any more
    });
    start->setOnCommand([this](const std::string& command) { runCommand(command); });
    notShown = std::move(startScreen);
    status = &column->add(std::make_unique<editor::StatusLine>(shared.painter, theme));
    status->setLength(ui::Length::natural());
    status->setOnProblems([this] { runCommand("problems.toggle"); });
    windowFrame->add(std::move(column));
    noticeView = &windowFrame->add(std::make_unique<editor::NoticeView>(
        shared.painter, theme,
        editor::NoticeView::Host{
            .close = [this](uint64_t notice) { shared.closeNotice(notice); },
            .run = [this](const std::string& command) { runCommand(command); },
        }));
    windowFrame->setNotices(*noticeView, *body);
    return frame;
}

// --- Keeping up -------------------------------------------------------------------

void AppWindow::refresh()
{
    if (closed)
    {
        return;
    }
    const editor::Workspace& workspace = shared.workspace;
    if (!workspace.findWindow(ownNumber))
    {
        panes->detach();
        closed = true;
        return;
    }
    panes->sync();
    bool showsStart = isMain() && shared.showsStart();
    showStart(showsStart);
    tree.setFocusBelowOverlays(showsStart ? start : &panes->focusedContent());

    std::vector<std::array<uint64_t, 4>> versions;
    for (uint64_t pane : workspace.layout(ownNumber).panes())
    {
        const editor::Tab* shown = workspace.findPane(pane)->activeTab();
        if (const editor::FileView* view = shown ? shown->view() : nullptr)
        {
            versions.push_back({view->file.number, view->file.buffer.version(), view->file.highlighter.version(),
                                view->file.problems.version()});
        }
    }
    bool isRenameOther = std::exchange(shownRename, shared.rename.changeCount()) != shared.rename.changeCount();
    if (versions != shownVersions || isRenameOther)
    {
        shownVersions = std::move(versions);
        tree.requestRedraw();
    }

    uint64_t notices = workspace.focusedWindow() == ownNumber ? shared.notices.version() : 0;
    if (notices != shownNotices)
    {
        shownNotices = notices;
        noticeView->setNotices(notices != 0 ? shared.notices.all() : std::span<const editor::Notice>());
    }
    status->setProblems(shared.problems.errorCount(), shared.problems.warningCount());

    // The status line shows the active file's path, unless a message
    // (loading, an error, "saved") is up; that's for the focused window, and
    // lasts until the next command.
    const editor::Tab* tab = shownFile();
    const editor::FileView* view = tab ? tab->view() : nullptr;
    const std::optional<editor::FileSession::Message>& message = workspace.files().message();
    if (message && workspace.focusedWindow() == ownNumber)
    {
        status->setText(message->text, message->isError ? editor::StatusKind::Error : editor::StatusKind::Normal);
    }
    else if (std::string problem = panes->findProblem(); view && !problem.empty())
    {
        status->setText(sentence(std::move(problem)), editor::StatusKind::Error);
    }
    else
    {
        status->setText(view ? pathText(view->file.buffer.path()) : "");
    }
    auto setTitle = [&](const std::string& title) {
        systemWindow.setTitle(title);
        titleBar->setTitle(title);
    };
    if (!view)
    {
        const editor::Tab* active = workspace.focusedPane(ownNumber).activeTab(); // a panel, or none
        setTitle(active && !isMain() ? std::format("{} - Osmium", editor::panelTitle(*active->panel())) : "Osmium");
        status->setDetail("");
        return;
    }
    const editor::Buffer& buffer = view->file.buffer;
    // Title: a dot while there are unsaved changes.
    setTitle(std::format("{}{} - Osmium", buffer.modified() ? "● " : "", pathText(buffer.path().filename())));
    // Detail: cursors, the primary caret's line and column, line endings.
    const editor::Cursor& caret = view->state.primaryCursor();
    std::string detail;
    if (view->state.cursors().size() > 1)
    {
        detail += std::format("{} cursors   ", view->state.cursors().size());
    }
    detail += buffer.isReadOnly() ? "read-only      " : "";
    detail += std::format("Ln {}, Col {}      {}      {}      {}", buffer.text().lineOf(caret.head) + 1, buffer.columnOf(caret.head) + 1,
                          editor::indentationName(buffer.indentation()), buffer.lineEnding() == editor::LineEnding::Crlf ? "CRLF" : "LF",
                          buffer::encodingName(buffer.encoding()));
    status->setDetail(std::move(detail));
}

void AppWindow::listStart()
{
    start->setContents(shared.recentFolders(),
                       editor::menuRows(editor::StartScreen::commands(), shared.userFiles.keymap(), {}));
}

void AppWindow::showStart(bool on)
{
    ui::Widget& wanted = on ? static_cast<ui::Widget&>(*start) : *panes;
    if (notShown.get() != &wanted)
    {
        return;
    }
    if (on)
    {
        listStart();
    }
    std::unique_ptr<ui::Widget> before = body->remove(on ? static_cast<ui::Widget&>(*panes) : *start);
    body->add(std::exchange(notShown, std::move(before)));
}

void AppWindow::resize(const editor::WindowSize& size)
{
    if (size.width > 0 && size.height > 0 && !systemWindow.isMaximized())
    {
        normalSize = {static_cast<uint32_t>(std::max(size.width, smallestWidth)),
                      static_cast<uint32_t>(std::max(size.height, smallestHeight))};
        systemWindow.resize(static_cast<int>(normalSize.width), static_cast<int>(normalSize.height), size.maximized);
    }
}

editor::WindowSize AppWindow::size() const
{
    return {static_cast<int>(normalSize.width), static_cast<int>(normalSize.height), systemWindow.isMaximized()};
}

// The file its title and status line are about: the active one, or with a
// panel active, the one that commands would go to, if it's in this window.
const editor::Tab* AppWindow::shownFile() const
{
    const editor::Workspace& workspace = shared.workspace;
    const editor::Tab* active = workspace.focusedPane(ownNumber).activeTab();
    if (!active || active->view())
    {
        return active;
    }
    const editor::Tab* file = workspace.fileTab();
    bool isHere = file && std::ranges::any_of(workspace.layout(ownNumber).panes(), [&](uint64_t pane) {
        return workspace.findPane(pane)->find(file->number) != nullptr;
    });
    return isHere ? file : nullptr;
}

void AppWindow::applySettings()
{
    if (closed)
    {
        return;
    }
    const editor::Settings& settings = shared.userFiles.settings();
    tree.setDisplayScale(scale());
    tree.requestLayout(); // the fonts may be others
    editor::TextViewStyle style;
    style.fontSize = editor::textSize(settings, shared.zoom);
    style.lineSpacing = static_cast<float>(settings.lineHeight);
    style.tabWidth = settings.tabWidth;
    style.closePairs = settings.closePairs;
    style.minimap = shared.minimap.value_or(settings.minimap);
    panes->setStyle(style);
    systemWindow.setOwnTitleBar(settings.ownTitleBar);
    titleBar->setOwn(settings.ownTitleBar);
    titleBar->setButtons(shared.buttons);
    // A document window's tabs are in its title bar. With the system's, they
    // have a row of their own, as in the main window.
    panes->setTitleTabs(!isMain() && settings.ownTitleBar ? &titleBar->tabBar() : nullptr, titleBar);
    updateFrame();
    restartBlink();
    refresh();
    updateInputArea();
    tree.requestRedraw(); // the colors
}

float AppWindow::scale() const
{
    return systemWindow.displayScale() * editor::zoomScale(shared.zoom);
}

// A touchpad scrolls by fractions of a notch.
void AppWindow::zoomByWheel(float notches)
{
    zoomNotches += notches;
    for (; zoomNotches >= 1; zoomNotches -= 1)
    {
        runCommand("zoom.textOut");
    }
    for (; zoomNotches <= -1; zoomNotches += 1)
    {
        runCommand("zoom.textIn");
    }
}

// The window was maximized or restored, or has another title bar.
void AppWindow::updateFrame()
{
    bool maximized = systemWindow.isMaximized();
    titleBar->setMaximized(maximized);
    const editor::Settings& settings = shared.userFiles.settings();
    bool ownFrame = settings.ownTitleBar && !maximized;
    // Where the system rounds the corners, it draws the line around them too.
    uint32_t border = render::packColor(shared.userFiles.theme().border); // 0xAABBGGRR
    border = (border & 0xFF) << 16 | (border & 0xFF00) | (border >> 16 & 0xFF);
    bool systemFrame = systemWindow.setSystemCorners(settings.ownTitleBar && settings.cornerRadius > 0, border);
    windowFrame->setVisible(ownFrame && !systemFrame);
    roundCorners = ownFrame && windowRenderer->isTransparent();
}

void AppWindow::updateInputArea()
{
    if (closed)
    {
        return;
    }
    tree.updateLayout(); // the tab bar may have just appeared, moving the text
    const editor::TextView* text = panes->focusedText();
    const editor::TextField* field = focusedField();
    if (!field && !text)
    {
        return; // a panel, without a caret
    }
    ui::Rect caret = field ? field->caretRect() : text->caretRect();
    systemWindow.setTextInputArea(caret.x, caret.y, caret.width, caret.height);
}

editor::TextField* AppWindow::focusedField() const
{
    return picker ? &picker->field() : panes->focusedField();
}

void AppWindow::showCaret(bool on)
{
    caretOn = on;
    panes->setCaretVisible(on);
    if (picker)
    {
        picker->field().setCaretVisible(on);
    }
}

void AppWindow::restartBlink()
{
    showCaret(true);
    nextBlink = Clock::now() + blinkInterval;
}

// --- A tab dragged between windows ------------------------------------------------

bool AppWindow::carryFrom(const AppWindow& from, float grabbedAt)
{
    if (&from == this)
    {
        return platform::startWindowDrag(systemWindow, systemWindow, tree.lastPointerX(), tree.lastPointerY());
    }
    // Its tab is the only one, at the left end of the top row.
    constexpr float halfRow = 16.0f; // logical pixels
    return platform::startWindowDrag(from.systemWindow, systemWindow, grabbedAt, halfRow * scale());
}

void AppWindow::setInvisible(bool on)
{
    if (on != invisible)
    {
        invisible = on;
        systemWindow.setOpacity(on ? 0.0f : 1.0f);
        tree.requestRedraw(); // which makes it take effect
    }
}

// --- The picker and the menu --------------------------------------------------------

// It lists what the shortcuts would do where the focus was, and that's where
// the chosen command goes.
void AppWindow::showPalette()
{
    closePicker();
    auto commands = std::make_shared<editor::PaletteList>(
        editor::paletteEntries(shared.recentCommands, shared.userFiles.keymap(), tree.keyContexts(),
                               shared.plugins.commands()));
    openPicker(std::move(commands), "palette.show", [this](const std::string& command) {
        std::erase(shared.recentCommands, command);
        shared.recentCommands.insert(shared.recentCommands.begin(), command);
        runCommand(command);
    });
}

void AppWindow::openPicker(std::shared_ptr<editor::PickerList> list, std::string_view showCommand,
                           std::function<void(const std::string& choice)> picked)
{
    closePicker();
    picker = &tree.showOverlay(std::make_unique<editor::Picker>(shared.painter, shared.userFiles.theme(),
                                                                std::move(list), showCommand));
    tree.setFocus(&picker->field());
    picker->field().setOnError(
        [this](const Error& error) { shared.workspace.files().showMessage(sentence(error.message), true); });
    auto fieldChanged = [this] {
        restartBlink();
        updateInputArea();
    };
    picker->setOnFieldChanged(fieldChanged);
    fieldChanged();
    picker->setOnClose([this, picked = std::move(picked)](const std::string& choice) {
        closePicker();
        if (!choice.empty())
        {
            picked(choice);
            shared.workspace.finishSwitch(); // there's no Ctrl to release
        }
    });
}

void AppWindow::closePicker()
{
    if (picker)
    {
        tree.closeOverlay(*std::exchange(picker, nullptr));
        restartBlink();
        updateInputArea();
    }
}

// The menu's popup, too, goes by where the focus was.
void AppWindow::openMenu(size_t index)
{
    closeMenu();
    tree.updateLayout(); // it decides whether the menu bar is folded
    editor::MenuBar& menuBar = titleBar->menuBar();
    const ui::Keymap& keymap = shared.userFiles.keymap();
    std::vector<editor::MenuRow> rows = menuBar.isFolded()
                                            ? editor::foldedMenuRows(keymap, tree.keyContexts())
                                            : editor::menuRows(editor::menus()[index], keymap, tree.keyContexts());
    showMenu(std::move(rows), menuBar.titleRect(index));
    menuBar.setOpen(index);
    menu->setOnSideways([this, index](int direction) {
        size_t count = titleBar->menuBar().count();
        openMenu((index + count + static_cast<size_t>(direction)) % count);
        menu->selectFirst();
    });
}

void AppWindow::openContextMenu(const editor::Menu& contents, float x, float y)
{
    closeMenu();
    showMenu(editor::menuRows(contents, shared.userFiles.keymap(), tree.keyContexts()), {x, y, 0, 0});
}

void AppWindow::showMenu(std::vector<editor::MenuRow> rows, const ui::Rect& anchor)
{
    menu = &tree.showOverlay(
        std::make_unique<editor::MenuPopup>(shared.painter, shared.userFiles.theme(), std::move(rows), anchor));
    tree.setFocus(menu);
    menu->setOnClose([this](std::string command) {
        closeMenu();
        if (!command.empty())
        {
            runCommand(command);
            shared.workspace.finishSwitch(); // there's no Ctrl to release
        }
    });
}

void AppWindow::closeMenu()
{
    if (menu)
    {
        tree.closeOverlay(*std::exchange(menu, nullptr));
        titleBar->menuBar().setOpen(std::nullopt);
        restartBlink();
    }
}

// --- Events and commands ----------------------------------------------------------

void AppWindow::runCommand(std::string_view name)
{
    if (!name.starts_with("menu."))
    {
        closeMenu(); // a shortcut for something else
    }
    if (tree.runCommand(name))
    {
        return;
    }
    if (name == "palette.show")
    {
        showPalette();
    }
    else if (name == "menu.open")
    {
        if (!picker && isMain())
        {
            openMenu(0);
            menu->selectFirst();
        }
    }
    else
    {
        shared.runCommand(*this, name);
    }
}

void AppWindow::handleKeyDown(const platform::Event& event)
{
    using SequenceResult = ui::KeySequence::Result;
    editor::FileSession& session = shared.workspace.files();
    bool wasWaiting = keySequence.waiting();
    ui::KeySequence::Outcome outcome = keySequence.press(event, shared.userFiles.keymap(), tree.keyContexts());
    ignoreText = outcome.result != SequenceResult::None && !event.modifiers.ctrl;
    if (wasWaiting && !keySequence.waiting())
    {
        session.clearMessage(); // the keys so far
        refresh();
    }
    switch (outcome.result)
    {
    case SequenceResult::None:
        tree.dispatch(event);
        break;
    case SequenceResult::Waiting:
        session.showMessage(std::format("{} …", ui::keysText(outcome.keys)));
        break;
    case SequenceResult::Abandoned:
        session.showMessage(std::format("{} isn't a shortcut", ui::keysText(outcome.keys)));
        break;
    case SequenceResult::Command:
        if (const editor::Command* command = editor::findCommand(outcome.command);
            command && (command->repeats || !event.repeat))
        {
            runCommand(command->name);
        }
        else if (!command && !event.repeat) // a plugin's
        {
            runCommand(outcome.command);
        }
        break;
    }
}

// Gives up on a sequence that's under way, as the user went elsewhere.
void AppWindow::cancelSequence()
{
    if (keySequence.waiting())
    {
        keySequence.reset();
        shared.workspace.files().clearMessage(); // the keys so far
        refresh();
    }
}

void AppWindow::handleEvent(const platform::Event& event)
{
    using platform::EventType;
    if (closed)
    {
        return;
    }
    if (event.type == EventType::MouseMoved)
    {
        pointerRests = Clock::now() + restsAfter;
    }
    else if (isUserInput(event.type) || event.type == EventType::MouseLeft || event.type == EventType::FocusLost)
    {
        pointerRests.reset();
    }
    switch (event.type)
    {
    case EventType::CloseRequested:
        runCommand("window.close");
        break;
    case EventType::Resized:
        closeMenu(); // its title may have moved
        if (!systemWindow.isMaximized())
        {
            normalSize = systemWindow.logicalSize();
        }
        tree.requestRedraw();
        break;
    case EventType::Exposed:
        hidden = false;
        tree.requestRedraw();
        break;
    case EventType::Hidden:
        hidden = true;
        waitBegan.reset();
        break;
    case EventType::Minimized:
        minimized = true;
        waitBegan.reset();
        break;
    case EventType::Restored:
        minimized = false;
        hidden = false;
        updateFrame();
        tree.requestRedraw();
        break;
    case EventType::Maximized:
        updateFrame();
        break;
    case EventType::DisplayScaleChanged:
        tree.setDisplayScale(scale());
        break;
    case EventType::FocusGained:
        focused = true;
        titleBar->setWindowFocused(true);
        restartBlink();
        shared.workspace.focusWindow(ownNumber);
        break;
    case EventType::FocusLost:
        focused = false;
        tree.cancelDrag();
        titleBar->setWindowFocused(false);
        closeMenu();
        cancelSequence();
        ignoreText = false;
        followCtrl({});
        shared.workspace.finishSwitch(); // Ctrl's release will go to another window
        restartBlink();                  // a steady caret while away: no blinking, no wake-ups
        break;
    case EventType::KeyDown:
        // Commands go to the workspace's focused window. That's this one,
        // unless the system didn't follow when the focus was to move.
        shared.workspace.focusWindow(ownNumber);
        // No shortcuts during a drag: they could close what's dragged.
        tree.isDragging() ? void(tree.dispatch(event)) : handleKeyDown(event);
        followCtrl(event.modifiers);
        break;
    case EventType::MouseDown:
        shared.workspace.focusWindow(ownNumber);
        cancelSequence();
        // A click elsewhere ends typing a new name; the text knows by itself.
        if (const editor::TextView* text = panes->focusedText(); !text || !text->bounds().contains(event.x, event.y))
        {
            shared.rename.cancel();
        }
        [[fallthrough]];
    case EventType::MouseUp:
    case EventType::MouseMoved:
        tree.dispatch(event);
        platform::setPointerShape(tree.pointerShape());
        break;
    case EventType::KeyUp:
        ignoreText = false;
        tree.dispatch(event);
        followCtrl(event.modifiers);
        if (!event.modifiers.ctrl)
        {
            shared.workspace.finishSwitch(); // Ctrl+Tab is over once Ctrl is released
        }
        break;
    case EventType::TextInput:
        if (!ignoreText)
        {
            shared.workspace.focusWindow(ownNumber);
            tree.dispatch(event);
        }
        break;
    case EventType::Wheel:
    case EventType::MouseLeft:
        tree.dispatch(event);
        break;
    case EventType::DragMoved: // these are the CarriedTab's,
    case EventType::DragDropped:
    case EventType::DragCancelled:
    case EventType::Quit: // and these for the whole app
    case EventType::SystemThemeChanged:
    case EventType::TasksPosted:
        break;
    }
    if (tree.needsRedraw() && isUserInput(event.type))
    {
        drawOnUntil = Clock::now() + drawOnAfterInput;
    }
}

// Names are links while it's held.
void AppWindow::followCtrl(const platform::Modifiers& modifiers)
{
    if (std::exchange(ctrlHeld, modifiers.ctrl) != modifiers.ctrl && !closed)
    {
        tree.modifiersChanged(modifiers);
        platform::setPointerShape(tree.pointerShape());
    }
}

// --- Drawing ----------------------------------------------------------------------

// Whether there's any point in drawing. On Wayland it also matters for
// speed: waiting for a hidden window takes 0.3 seconds each time.
bool AppWindow::visible() const
{
    return !closed && !minimized && !hidden;
}

bool AppWindow::caretBlinks() const
{
    if (!visible() || !focused || !shared.userFiles.settings().caretBlink)
    {
        return false;
    }
    const editor::Tab* active = shared.workspace.focusedPane(ownNumber).activeTab();
    return focusedField() || (active && active->view());
}

std::optional<AppWindow::Step> AppWindow::nextStep()
{
    std::optional<Step> next;
    if (visible() && tree.needsRedraw())
    {
        next = frameStart ? Step{*frameStart, *frameStart} : Step{waitFrom, waitFrom + longestWait};
        wantedSince = wantedSince.value_or(Clock::now());
    }
    if (caretBlinks() && (!next || nextBlink < next->due))
    {
        next = Step{nextBlink, nextBlink};
    }
    if (visible() && pointerRests && (!next || *pointerRests < next->due))
    {
        next = Step{*pointerRests, *pointerRests};
    }
    return next;
}

Result<void> AppWindow::step()
{
    Clock::time_point now = Clock::now();
    if (caretBlinks() && now >= nextBlink)
    {
        showCaret(!caretOn);
        nextBlink = now + blinkInterval;
    }
    if (visible() && pointerRests && now >= *pointerRests)
    {
        pointerRests.reset();
        tree.pointerRested();
    }
    if (!visible() || !tree.needsRedraw())
    {
        return {};
    }
    if (!frameStart)
    {
        if (now >= waitFrom)
        {
            waitForWindow();
        }
        return {};
    }
    return now >= *frameStart ? draw() : Result<void>();
}

void AppWindow::waitForWindow()
{
    // Another window may have come first, and with it the refresh this one
    // was to wait for. It's ready at once then, and when the refresh was can
    // only be worked out.
    std::chrono::nanoseconds refresh = systemWindow.refreshInterval();
    Clock::time_point asked = Clock::now();
    std::optional<Clock::time_point> expected;
    if (!waitBegan)
    {
        waitBegan = asked;
        if (wantedSince && *wantedSince <= waitFrom)
        {
            waitBegan = std::min(asked, waitFrom);
            expected = pacer.expectedReady(refresh);
        }
    }
    bool ready = windowRenderer->waitForFrame(longestWait);
    Clock::time_point now = Clock::now();
    if (ready)
    {
        bool atOnce = now - asked < render::FramePacer::realWait;
        Clock::time_point ended = atOnce && expected ? std::min(now, *expected) : now;
        frameStart = pacer.frameStart(*waitBegan, ended, refresh);
        waitBegan.reset();
    }
    else
    {
        waitFrom = now - *waitBegan < patience ? now : now + retryDelay;
    }
}

Result<void> AppWindow::draw()
{
    // Counted from when it was to start: if another window's frame came
    // first, this one should be started earlier next time.
    Clock::time_point began = Clock::now();
    if (began - *frameStart < patience)
    {
        began = *frameStart;
    }
    frameStart.reset();
    wantedSince.reset();
    waitFrom = began;

    // A Retry means the swapchain had to be rebuilt first, so try once more
    // right away. Only once: the window may still be changing (e.g.
    // mid-resize), so then it's left alone for a moment.
    constexpr int maxAttempts = 2;
    for (int attempt = 0; attempt < maxAttempts; ++attempt)
    {
        platform::PixelSize size = systemWindow.pixelSize();
        drawList.clear();
        tree.setSize(static_cast<float>(size.width), static_cast<float>(size.height));
        if (Result<void> widgets = tree.draw(drawList); !widgets)
        {
            return widgets;
        }
        if (roundCorners)
        {
            double radius = shared.userFiles.settings().cornerRadius * systemWindow.displayScale();
            drawList.roundCorners(static_cast<float>(size.width), static_cast<float>(size.height),
                                  static_cast<uint8_t>(std::min(std::round(radius), 255.0)),
                                  static_cast<uint8_t>(windowFrame->thickness()), shared.userFiles.theme().border);
        }
        for (editor::TextPainter* painter : {&shared.painter, &shared.textPainter})
        {
            if (Result<void> uploaded = painter->upload(); !uploaded)
            {
                return uploaded;
            }
        }
        Result<render::FrameOutcome> frame =
            windowRenderer->drawFrame(size, shared.userFiles.theme().background, drawList);
        if (!frame)
        {
            return std::unexpected(frame.error());
        }
        if (*frame == render::FrameOutcome::Retry)
        {
            tree.requestRedraw();
            waitFrom = Clock::now() + retryDelay;
            continue;
        }
        if (*frame == render::FrameOutcome::Presented)
        {
            drawn = true;
            pacer.frameDrawn(Clock::now() - began, std::chrono::nanoseconds(windowRenderer->lastGpuDrawTime()));
            std::optional<Clock::time_point> expected = pacer.expectedReady(systemWindow.refreshInterval());
            waitFrom = expected ? *expected - waitAhead : began;
        }
        break; // something that moves may want another frame, but in its own time
    }
    if (Clock::now() < drawOnUntil)
    {
        tree.requestRedraw();
    }
    return {};
}

} // namespace osmium::app
