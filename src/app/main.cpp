// Osmium's entry point: creates the window and the renderer, then runs the
// main loop (spec §6.2). The loop sleeps until an event arrives and draws a
// frame only when something on screen changed, so an idle editor uses no CPU
// and no GPU (spec §1).
//
// What's in the window is a tree of widgets (src/ui): the title bar with the
// menu, the panes with their tabs and text, and the status line. Shortcuts
// run commands by name (editor/Commands.h): the focused widget is asked to
// carry one out, then its parents, and what's left (files, tabs and panes)
// is passed on here to the editor::Workspace, which owns all of those.

#include "core/File.h"
#include "core/Log.h"
#include "core/WorkerPool.h"
#include "editor/CommandPalette.h"
#include "editor/Commands.h"
#include "editor/Menu.h"
#include "editor/MenuPopup.h"
#include "editor/PaneArea.h"
#include "editor/StatusLine.h"
#include "editor/TextPainter.h"
#include "editor/TextView.h"
#include "editor/TitleBar.h"
#include "editor/UserFiles.h"
#include "editor/Workspace.h"
#include "platform/Platform.h"
#include "render/FramePacer.h"
#include "render/Renderer.h"
#include "text/Font.h"
#include "ui/Box.h"
#include "ui/Keymap.h"
#include "ui/Tree.h"

#include <slag/native/D3D12Agility.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Windows only (expands to nothing elsewhere): tells D3D12 where the Agility
// SDK runtime that Slag needs is, in D3D12\ next to the executable.
#if defined(OSMIUM_AGILITY_SDK_VERSION)
SLAG_D3D12_AGILITY_SDK_EXPORTS(OSMIUM_AGILITY_SDK_VERSION, ".\\D3D12\\")
#endif

namespace {

using namespace osmium;

constexpr std::string_view openHint = "Ctrl+O to open a file";

// How long to go on drawing after input that changed something, even if
// nothing else does. Windows shows the first frame after a pause a refresh
// late, so without this each key typed would be (spec §10.5).
#if defined(_WIN32)
constexpr std::chrono::milliseconds drawOnAfterInput{500};
#else
constexpr std::chrono::milliseconds drawOnAfterInput{0};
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

// Everything the loop decides from events between two frames.
struct LoopState
{
    bool running = true;
    bool minimized = false;
    bool hidden = false; // on another desktop, for example

    // Whether there's any point in drawing. On Wayland it also matters for
    // speed: waiting for a hidden window takes 0.3 seconds each time.
    bool visible() const
    {
        return !minimized && !hidden;
    }
};

// The caret's blink (spec §13, M2: it blinks whenever the window has focus).
constexpr std::chrono::milliseconds blinkInterval{530};

// The title bar's buttons, in the desktop's order. KDE and others keep it
// in GTK's settings; without those it's the usual one.
editor::ButtonLayout desktopButtons()
{
    std::string settings;
    if (std::filesystem::path config = platform::configFolder(); !config.empty())
    {
        if (Result<std::vector<std::byte>> file = readFile(config.parent_path() / "gtk-3.0" / "settings.ini"))
        {
            settings.assign(reinterpret_cast<const char*>(file->data()), file->size());
        }
    }
    return editor::readButtonLayout(settings);
}

int run(render::BlendSpace blendSpace)
{
    // The bundled font, read from the source tree for now (installing
    // assets next to the executable comes with packaging).
    Result<text::Font> font = text::Font::loadFile(OSMIUM_ASSETS_DIR "/fonts/JetBrainsMono-Regular.ttf");
    if (!font)
    {
        logError("{}", font.error().message);
        return EXIT_FAILURE;
    }
    Result<platform::Window> window = platform::Window::create({.title = "Osmium"});
    if (!window)
    {
        logError("{}", window.error().message);
        return EXIT_FAILURE;
    }
    Result<platform::NativeWindowHandle> handle = window->nativeHandle();
    if (!handle)
    {
        logError("{}", handle.error().message);
        return EXIT_FAILURE;
    }
    Result<std::unique_ptr<render::Renderer>> renderer = render::Renderer::create(*handle, window->pixelSize());
    if (!renderer)
    {
        logError("{}", renderer.error().message);
        return EXIT_FAILURE;
    }
    (*renderer)->setBlendSpace(blendSpace);

    // Everything draws text through one painter, which owns the glyph cache
    // and its textures.
    editor::TextPainter painter(*font, **renderer);

    // The user's settings, theme and shortcuts. Mistakes in them are shown
    // once there's a status line.
    editor::UserFiles userFiles(platform::configFolder());
    const editor::Theme& theme = userFiles.theme();
    std::vector<std::string> startProblems = userFiles.setSystemDark(platform::systemPrefersDark());
    for (auto load : {&editor::UserFiles::loadSettings, &editor::UserFiles::loadKeys})
    {
        std::ranges::move((userFiles.*load)(), std::back_inserter(startProblems));
    }

    window->startTextInput();
    render::DrawList drawList;
    LoopState state;

    // The open files, and the panes and tabs they're in. Jobs run on the pool, and what they return comes back to the main thread. (Not
    // after the loop has stopped: results posted then never run.)
    WorkerPool pool;
    ui::KeySequence keySequence;
    std::function<void(const std::filesystem::path&)> reloadUserFile; // these are set below
    std::function<void()> refreshChrome;
    std::function<void()> changed;
    editor::Workspace workspace(
        {
            .runInBackground =
                [&](editor::FileSession::Job job) {
                    pool.submit([job = std::move(job)] { platform::postToMainThread(job()); });
                },
            .askUnsaved =
                [&](const std::filesystem::path& path) {
                    std::array<std::string, 3> buttons = {"Save", "Don't Save", "Cancel"};
                    size_t choice = platform::showMessageBox(
                        *window, "Unsaved changes",
                        std::format("Save the changes to {}?", pathText(path.filename())), buttons, 0, 2);
                    return choice == 0   ? editor::UnsavedChoice::Save
                           : choice == 1 ? editor::UnsavedChoice::Discard
                                         : editor::UnsavedChoice::Cancel;
                },
            .saved = [&](const std::filesystem::path& path) { reloadUserFile(path); },
            .activeChanged = [&] { changed(); },
            .changed = [&] { refreshChrome(); },
        },
        userFiles.settings().tabWidth);
    editor::FileSession& session = workspace.files();

    // The window: the title bar, the panes, and the status line along the
    // bottom.
    auto frameWidget = std::make_unique<editor::WindowFrame>(theme);
    editor::WindowFrame& windowFrame = *frameWidget;
    auto column = std::make_unique<ui::Box>(ui::Direction::Column);
    editor::TitleBar& titleBar = column->add(std::make_unique<editor::TitleBar>(painter, theme, desktopButtons()));
    titleBar.setLength(ui::Length::natural());
    editor::PaneArea& panes =
        column->add(std::make_unique<editor::PaneArea>(painter, theme, workspace, std::string(openHint)));
    editor::StatusLine& status = column->add(std::make_unique<editor::StatusLine>(painter, theme));
    status.setLength(ui::Length::natural());
    windowFrame.add(std::move(column));
    ui::Tree tree(std::move(frameWidget), window->displayScale());
    tree.setFocus(&panes.focusedView());

    // Brings the window up to date: panes and tabs, title and status line.
    // The status line shows the active file's path, unless a message
    // (loading, an error, "saved") is up; a message lasts until the next
    // command.
    refreshChrome = [&] {
        panes.sync();
        tree.setFocusBelowOverlays(&panes.focusedView());
        const editor::Tab* tab = workspace.activeTab();
        if (session.message())
        {
            status.setText(session.message()->text,
                           session.message()->isError ? editor::StatusKind::Error : editor::StatusKind::Normal);
        }
        else
        {
            status.setText(tab ? pathText(tab->file.buffer.path()) : "");
        }
        auto setTitle = [&](const std::string& title) {
            window->setTitle(title);
            titleBar.setTitle(title);
        };
        if (!tab)
        {
            setTitle("Osmium");
            status.setDetail("");
            return;
        }
        const editor::Buffer& buffer = tab->file.buffer;
        // Title: a dot while there are unsaved changes.
        setTitle(std::format("{}{} - Osmium", buffer.modified() ? "● " : "", pathText(buffer.path().filename())));
        // Detail: cursors, the primary caret's line and column, line endings.
        const editor::Cursor& caret = tab->state.primaryCursor();
        std::string detail;
        if (tab->state.cursors().size() > 1)
        {
            detail += std::format("{} cursors   ", tab->state.cursors().size());
        }
        detail += std::format("Ln {}, Col {}   {}", buffer.text().lineOf(caret.head) + 1,
                              buffer.columnOf(caret.head) + 1,
                              buffer.lineEnding() == editor::LineEnding::Crlf ? "CRLF" : "LF");
        status.setDetail(std::move(detail));
    };

    // The caret blinks while the window has focus; any change shows it
    // again and restarts the blink.
    bool focused = true;
    bool caretOn = true;
    auto nextBlink = std::chrono::steady_clock::now() + blinkInterval;
    editor::CommandPalette* palette = nullptr; // while it's open
    auto showCaret = [&](bool on) {
        caretOn = on;
        panes.setCaretVisible(on);
        if (palette)
        {
            palette->field().setCaretVisible(on);
        }
    };
    auto restartBlink = [&] {
        showCaret(true);
        nextBlink = std::chrono::steady_clock::now() + blinkInterval;
    };

    // Tells the input method where the caret is, for its popup.
    auto updateInputArea = [&] {
        tree.updateLayout(); // the tab bar may have just appeared, moving the text
        ui::Rect caret = palette ? palette->field().caretRect() : panes.focusedView().caretRect();
        window->setTextInputArea(caret.x, caret.y, caret.width, caret.height);
    };

    // After a command that moved a cursor or edited: show the caret, and
    // bring everything around the text up to date.
    changed = [&] {
        session.clearMessage();
        restartBlink();
        refreshChrome();
        updateInputArea();
    };
    panes.setOnChanged(changed);
    panes.setOnError([&](const Error& error) { session.showMessage(sentence(error.message), true); });

    // Ctrl+O while a dialog is up would open a second one.
    bool dialogShown = false;
    auto openDialog = [&] {
        if (dialogShown)
        {
            return;
        }
        dialogShown = true;
        platform::showOpenFileDialog(*window, [&](std::optional<std::filesystem::path> path) {
            dialogShown = false;
            if (path)
            {
                session.open(*path);
            }
        });
    };
    auto saveAsDialog = [&] {
        const editor::Tab* tab = workspace.activeTab();
        if (dialogShown || !tab)
        {
            return;
        }
        dialogShown = true;
        platform::showSaveFileDialog(
            *window, tab->file.buffer.path(),
            [&, number = tab->file.number](std::optional<std::filesystem::path> path) {
                dialogShown = false;
                if (path)
                {
                    session.saveAs(number, *path);
                }
            });
    };

    // The window was maximized or restored, or has another title bar.
    auto updateFrame = [&] {
        bool maximized = window->isMaximized();
        titleBar.setMaximized(maximized);
        windowFrame.setVisible(userFiles.settings().ownTitleBar && !maximized);
    };

    // Brings everything in line with the settings and the theme.
    auto applySettings = [&] {
        const editor::Settings& settings = userFiles.settings();
        editor::TextViewStyle style;
        style.fontSize = static_cast<float>(settings.fontSize);
        style.lineSpacing = static_cast<float>(settings.lineHeight);
        style.tabWidth = settings.tabWidth;
        session.setTabWidth(settings.tabWidth);
        panes.setStyle(style);
        window->setOwnTitleBar(settings.ownTitleBar);
        titleBar.setOwn(settings.ownTitleBar);
        updateFrame();
        restartBlink();
        refreshChrome();
        updateInputArea();
        tree.requestRedraw(); // the colors
    };
    // Shows the first mistake in the user's files; the log has them all.
    auto report = [&](const std::vector<std::string>& problems) {
        for (const std::string& problem : problems)
        {
            logError("{}", problem);
        }
        if (!problems.empty())
        {
            std::string more = problems.size() > 1 ? std::format(" (and {} more)", problems.size() - 1) : "";
            session.showMessage(problems.front() + more, true);
        }
    };
    reloadUserFile = [&](const std::filesystem::path& saved) {
        switch (userFiles.kindOf(saved))
        {
        case editor::UserFiles::Kind::None:
            break;
        case editor::UserFiles::Kind::Keys:
            report(userFiles.loadKeys());
            break;
        case editor::UserFiles::Kind::Settings:
        {
            std::vector<std::string> problems = userFiles.loadSettings();
            applySettings();
            report(problems);
            break;
        }
        }
    };
    applySettings();
    report(startProblems);

    auto edit = [&](const Result<std::filesystem::path>& path) {
        if (path)
        {
            session.open(*path);
        }
        else
        {
            session.showMessage(sentence(path.error().message), true);
        }
    };

    // The command palette. It lists what the shortcuts would do where the
    // focus was, and that's where the chosen command goes.
    std::vector<std::string> recentCommands; // run from it, the latest first
    std::function<void(std::string_view)> runCommand;
    editor::MenuPopup* menu = nullptr; // while one is open
    auto showPalette = [&] {
        if (palette)
        {
            return;
        }
        std::vector<editor::PaletteEntry> entries = editor::paletteEntries(recentCommands, userFiles.keymap(), tree.keyContexts());
        palette = &tree.showOverlay(std::make_unique<editor::CommandPalette>(painter, theme, std::move(entries)));
        tree.setFocus(&palette->field());
        palette->field().setOnError([&](const Error& error) { session.showMessage(sentence(error.message), true); });
        auto fieldChanged = [&] {
            restartBlink();
            updateInputArea();
        };
        palette->setOnFieldChanged(fieldChanged);
        fieldChanged();
        palette->setOnClose([&](std::string command) {
            tree.closeOverlay(*std::exchange(palette, nullptr));
            restartBlink();
            updateInputArea();
            if (command.empty())
            {
                return;
            }
            std::erase(recentCommands, command);
            recentCommands.insert(recentCommands.begin(), command);
            runCommand(command);
            workspace.finishSwitch(); // there's no Ctrl to release
        });
    };

    // The menu. Its popup, too, goes by where the focus was.
    editor::MenuBar& menuBar = titleBar.menuBar();
    auto closeMenu = [&] {
        if (menu)
        {
            tree.closeOverlay(*std::exchange(menu, nullptr));
            menuBar.setOpen(std::nullopt);
            restartBlink();
        }
    };
    std::function<void(size_t)> openMenu = [&](size_t index) {
        closeMenu();
        tree.updateLayout(); // it decides whether the menu bar is folded
        std::vector<editor::MenuRow> rows =
            menuBar.isFolded() ? editor::foldedMenuRows(userFiles.keymap(), tree.keyContexts())
                               : editor::menuRows(editor::menus()[index], userFiles.keymap(), tree.keyContexts());
        menu = &tree.showOverlay(
            std::make_unique<editor::MenuPopup>(painter, theme, std::move(rows), menuBar.titleRect(index)));
        tree.setFocus(menu);
        menuBar.setOpen(index);
        menu->setOnClose([&](std::string command) {
            closeMenu();
            if (!command.empty())
            {
                runCommand(command);
                workspace.finishSwitch(); // there's no Ctrl to release
            }
        });
        menu->setOnSideways([&, index](int direction) {
            size_t count = menuBar.count();
            openMenu((index + count + static_cast<size_t>(direction)) % count);
            menu->selectFirst();
        });
    };
    menuBar.setOnOpen(openMenu);

    auto quit = [&] { session.whenAllHandled([&] { state.running = false; }); };
    titleBar.setOnButton([&](editor::WindowButton button) {
        switch (button)
        {
        case editor::WindowButton::Minimize: window->minimize(); break;
        case editor::WindowButton::Maximize: window->toggleMaximized(); break;
        case editor::WindowButton::Close: quit(); break;
        }
    });
    titleBar.setOnSystemMenu([&](float x, float y) { window->showSystemMenu(x, y); });
    // While a popup is up, a click on the title bar only closes it.
    window->setMoveArea([&](float x, float y) { return !tree.hasOverlays() && titleBar.isMoveArea(x, y); });

    // The commands no widget carries out.
    struct AppCommand
    {
        std::string_view name;
        std::function<void()> run;
    };
    using editor::Side;
    const AppCommand appCommands[] = {
        {"file.open", openDialog},
        {"file.save",
         [&] {
             if (const editor::Tab* tab = workspace.activeTab())
             {
                 session.save(tab->file.number);
             }
         }},
        {"file.saveAs", saveAsDialog},
        {"file.close", [&] { workspace.closeTab(workspace.focusedPane().active); }},
        {"file.nextRecent", [&] { workspace.switchRecent(true); }},
        {"file.previousRecent", [&] { workspace.switchRecent(false); }},
        {"pane.splitRight", [&] { workspace.split(Side::Right); }},
        {"pane.splitDown", [&] { workspace.split(Side::Down); }},
        {"pane.focusLeft", [&] { workspace.focusSide(Side::Left); }},
        {"pane.focusRight", [&] { workspace.focusSide(Side::Right); }},
        {"pane.focusUp", [&] { workspace.focusSide(Side::Up); }},
        {"pane.focusDown", [&] { workspace.focusSide(Side::Down); }},
        {"tab.moveLeft", [&] { workspace.moveTab(Side::Left); }},
        {"tab.moveRight", [&] { workspace.moveTab(Side::Right); }},
        {"tab.moveUp", [&] { workspace.moveTab(Side::Up); }},
        {"tab.moveDown", [&] { workspace.moveTab(Side::Down); }},
        {"keys.edit", [&] { edit(userFiles.keysFile()); }},
        {"settings.edit", [&] { edit(userFiles.settingsFile()); }},
        {"theme.edit", [&] { edit(userFiles.themeFile()); }},
        {"palette.show", showPalette},
        {"menu.open",
         [&] {
             if (!palette)
             {
                 openMenu(0);
                 menu->selectFirst();
             }
         }},
        {"window.close", quit},
    };
    runCommand = [&](std::string_view name) {
        if (!name.starts_with("menu."))
        {
            closeMenu(); // a shortcut for something else
        }
        if (tree.runCommand(name))
        {
            return;
        }
        auto command = std::ranges::find(appCommands, name, &AppCommand::name);
        if (command != std::end(appCommands))
        {
            command->run();
        }
    };

    // A key that was used up by a shortcut may also arrive as typed text
    // (the S of "Ctrl+K S"): that must not end up in the file. Only until
    // the key is released, as text from an input method comes without one.
    bool ignoreText = false;
    auto handleKeyDown = [&](const platform::Event& event) {
        using Result = ui::KeySequence::Result;
        bool wasWaiting = keySequence.waiting();
        ui::KeySequence::Outcome outcome = keySequence.press(event, userFiles.keymap(), tree.keyContexts());
        ignoreText = outcome.result != Result::None && !event.modifiers.ctrl;
        if (wasWaiting && !keySequence.waiting())
        {
            session.clearMessage(); // the keys so far
            refreshChrome();
        }
        switch (outcome.result)
        {
        case Result::None:
            tree.dispatch(event);
            break;
        case Result::Waiting:
            session.showMessage(std::format("{} …", ui::keysText(outcome.keys)));
            break;
        case Result::Abandoned:
            session.showMessage(std::format("{} isn't a shortcut", ui::keysText(outcome.keys)));
            break;
        case Result::Command:
            if (const editor::Command* command = editor::findCommand(outcome.command);
                command && (command->repeats || !event.repeat))
            {
                runCommand(command->name);
            }
            break;
        }
    };

    // Gives up on a sequence that's under way, as the user went elsewhere.
    auto cancelSequence = [&] {
        if (keySequence.waiting())
        {
            keySequence.reset();
            session.clearMessage(); // the keys so far
            refreshChrome();
        }
    };

    std::chrono::steady_clock::time_point drawOnUntil;
    auto handleEvent = [&](const platform::Event& event) {
        using platform::EventType;
        switch (event.type)
        {
        case EventType::Quit:
            quit();
            break;
        case EventType::Resized:
            closeMenu(); // its title may have moved
            tree.requestRedraw();
            break;
        case EventType::Exposed:
            state.hidden = false;
            tree.requestRedraw();
            break;
        case EventType::Hidden:
            state.hidden = true;
            break;
        case EventType::Minimized:
            state.minimized = true;
            break;
        case EventType::Restored:
            state.minimized = false;
            state.hidden = false;
            updateFrame();
            tree.requestRedraw();
            break;
        case EventType::Maximized:
            updateFrame();
            break;
        case EventType::SystemThemeChanged:
        {
            std::vector<std::string> problems = userFiles.setSystemDark(platform::systemPrefersDark());
            tree.requestRedraw();
            report(problems);
            break;
        }
        case EventType::DisplayScaleChanged:
            tree.setDisplayScale(window->displayScale());
            break;
        case EventType::FocusGained:
            focused = true;
            titleBar.setWindowFocused(true);
            restartBlink();
            break;
        case EventType::FocusLost:
            focused = false;
            tree.cancelDrag();
            titleBar.setWindowFocused(false);
            closeMenu();
            cancelSequence();
            ignoreText = false;
            workspace.finishSwitch(); // Ctrl's release will go to another window
            restartBlink(); // a steady caret while away: no blinking, no wake-ups
            break;
        case EventType::KeyDown:
            // No shortcuts during a drag: they could close what's dragged.
            tree.isDragging() ? void(tree.dispatch(event)) : handleKeyDown(event);
            break;
        case EventType::MouseDown:
            cancelSequence();
            [[fallthrough]];
        case EventType::MouseUp:
        case EventType::MouseMoved:
            tree.dispatch(event);
            platform::setPointerShape(tree.pointerShape());
            break;
        case EventType::TasksPosted:
            platform::runPostedTasks();
            break;
        case EventType::KeyUp:
            ignoreText = false;
            tree.dispatch(event);
            if (!event.modifiers.ctrl)
            {
                workspace.finishSwitch(); // Ctrl+Tab is over once Ctrl is released
            }
            break;
        case EventType::TextInput:
            if (!ignoreText)
            {
                tree.dispatch(event);
            }
            break;
        case EventType::Wheel:
        case EventType::MouseLeft:
            tree.dispatch(event);
            break;
        }
        if (tree.needsRedraw() && isUserInput(event.type))
        {
            drawOnUntil = std::chrono::steady_clock::now() + drawOnAfterInput;
        }
    };

    render::FramePacer pacer;
    std::chrono::steady_clock::time_point frameBegan;
    while (state.running)
    {
        // Draw only if something changed since the last frame. First wait
        // until the window can take a frame, and on until there's just time
        // to make it. Then handle what came in meanwhile, so the frame shows
        // the newest input.
        if (tree.needsRedraw() && state.visible())
        {
            auto waitBegan = std::chrono::steady_clock::now();
            bool ready = (*renderer)->waitForFrame();
            if (ready)
            {
                auto waitEnded = std::chrono::steady_clock::now();
                platform::sleepUntil(pacer.frameStart(waitBegan, waitEnded, window->refreshInterval()));
            }
            frameBegan = std::chrono::steady_clock::now();
            while (std::optional<platform::Event> event = platform::pollEvent())
            {
                handleEvent(*event);
            }
            if (!ready || !state.running)
            {
                continue;
            }
        }
        // A Retry means the swapchain had to be rebuilt first, so try once
        // more right away. Only once: if the window is still changing (e.g.
        // mid-resize), the next event brings us back here, instead of
        // spinning in this loop.
        constexpr int maxAttempts = 2;
        for (int attempt = 0; attempt < maxAttempts && tree.needsRedraw() && state.visible(); ++attempt)
        {
            platform::PixelSize size = window->pixelSize();
            drawList.clear();
            tree.setSize(static_cast<float>(size.width), static_cast<float>(size.height));
            Result<void> laidOut = tree.draw(drawList);
            if (laidOut)
            {
                laidOut = painter.upload();
            }
            if (!laidOut)
            {
                logError("{}", laidOut.error().message);
                return EXIT_FAILURE;
            }
            Result<render::FrameOutcome> frame = (*renderer)->drawFrame(size, theme.background, drawList);
            if (!frame)
            {
                logError("{}", frame.error().message);
                return EXIT_FAILURE;
            }
            if (*frame == render::FrameOutcome::Retry)
            {
                tree.requestRedraw();
            }
            else if (*frame == render::FrameOutcome::Presented)
            {
                pacer.frameDrawn(std::chrono::steady_clock::now() - frameBegan,
                                 std::chrono::nanoseconds((*renderer)->lastGpuDrawTime()));
            }
        }

        if (state.visible() && std::chrono::steady_clock::now() < drawOnUntil)
        {
            tree.requestRedraw();
            continue;
        }

        // Sleep until something happens, then handle everything that's
        // waiting, so a burst of events (e.g. a resize drag) costs one frame.
        // While the caret blinks, sleep no later than its next blink.
        if (focused && userFiles.settings().caretBlink && (workspace.activeTab() || palette) && state.visible())
        {
            auto now = std::chrono::steady_clock::now();
            auto wait = std::chrono::duration_cast<std::chrono::milliseconds>(nextBlink - now);
            std::optional<platform::Event> event = platform::waitEventFor(std::max(wait, std::chrono::milliseconds{0}));
            if (event)
            {
                handleEvent(*event);
            }
            if (std::chrono::steady_clock::now() >= nextBlink)
            {
                showCaret(!caretOn);
                nextBlink = std::chrono::steady_clock::now() + blinkInterval;
            }
        }
        else
        {
            handleEvent(platform::waitEvent());
        }
        while (std::optional<platform::Event> event = platform::pollEvent())
        {
            handleEvent(*event);
        }
    }
    return EXIT_SUCCESS;
}

} // namespace

int main(int argc, char** argv)
{
    // --linear: blend in linear light instead of sRGB space (spec §10.3).
    osmium::render::BlendSpace blendSpace = osmium::render::BlendSpace::Srgb;
    for (int i = 1; i < argc; ++i)
    {
        if (std::string_view(argv[i]) == "--linear")
        {
            blendSpace = osmium::render::BlendSpace::Linear;
        }
    }

    if (osmium::Result<void> started = osmium::platform::initialize(); !started)
    {
        osmium::logError("{}", started.error().message);
        return EXIT_FAILURE;
    }
    // run() owns the window, the renderer and the worker pool, so all are
    // gone before the platform layer shuts down.
    int exitCode = run(blendSpace);
    osmium::platform::shutdown();
    return exitCode;
}
