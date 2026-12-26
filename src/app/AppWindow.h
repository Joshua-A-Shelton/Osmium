#pragma once

// One window, with everything that's its own (spec §10.5): the system's
// window and what draws it, the widgets, the command palette (or quick open) and the menu,
// the caret's blink, and when its frames are drawn.
//
// What's in it comes from the editor::Workspace, by the number the window
// has there; refresh() brings it up to date. The main window has a menu, the
// others (document windows) don't. Everything windows have in common is
// main.cpp's, and reaches them through AppWindow::Shared.

#include "core/Error.h"
#include "editor/ButtonImages.h"
#include "editor/LanguageServers.h"
#include "editor/Menu.h"
#include "editor/MenuPopup.h"
#include "editor/NoticeView.h"
#include "editor/Notices.h"
#include "editor/PaneArea.h"
#include "editor/PanelWidgets.h"
#include "editor/Plugins.h"
#include "editor/ProblemList.h"
#include "editor/Picker.h"
#include "editor/Rename.h"
#include "editor/SavedSession.h"
#include "editor/StartScreen.h"
#include "editor/StatusLine.h"
#include "editor/TextPainter.h"
#include "editor/TitleBar.h"
#include "editor/UserFiles.h"
#include "editor/Workspace.h"
#include "editor/Zoom.h"
#include "platform/Platform.h"
#include "render/FramePacer.h"
#include "render/Renderer.h"
#include "render/WindowRenderer.h"
#include "ui/Box.h"
#include "ui/Keymap.h"
#include "ui/Tree.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace osmium::app {

class AppWindow
{
public:
    using Clock = std::chrono::steady_clock;

    // What all windows use. It must outlive them.
    struct Shared
    {
        render::Renderer& renderer;
        editor::TextPainter& painter;     // for all but
        editor::TextPainter& textPainter; // files' text
        editor::UserFiles& userFiles;
        editor::Workspace& workspace;
        editor::PanelWidgets& panels;
        editor::PaneArea::Finding finding;
        editor::ButtonImages& buttonImages;
        editor::ButtonLayout buttons; // applySettings() after changing these or the images,
        const editor::Zoom& zoom;     // or one of these
        const std::optional<bool>& minimap; // whether to show it, instead of what the setting says
        const editor::Notices& notices; // shown in the workspace's focused window
        const editor::ProblemList& problems; // for the status line
        editor::LanguageServers& servers;
        const editor::Plugins& plugins; // for the palette
        std::function<void()> goToDefinition; // of the name at the cursor
        editor::Rename& rename;
        std::function<void()> startRename; // of the same name
        std::function<void(uint64_t notice)> closeNotice;
        // The new window, by its number, that was made by dragging a tab
        // outside: it goes where the pointer is.
        std::optional<uint64_t> tornOff;
        std::vector<std::string> recentCommands; // run from the palette, the latest first
        // A drag has left the window: it's to go on in others. Empty if the
        // system can't do that; then a tab can only be dropped outside.
        std::function<void(AppWindow& from, std::unique_ptr<ui::Drag> drag)> dragLeaves;
        // For the start screen: whether it's to be there instead of the panes,
        // what it lists (the latest first), and what opens one of them.
        std::function<bool()> showsStart;
        std::function<std::vector<std::filesystem::path>()> recentFolders;
        std::function<void(const std::filesystem::path& folder)> openFolder;
        // Carries out a command that isn't the window's own.
        std::function<void(AppWindow& from, std::string_view name)> runCommand;
        // A cursor moved or a text was edited, in any window.
        std::function<void()> changed;
    };

    // `number` is the window's in the workspace.
    static Result<std::unique_ptr<AppWindow>> create(Shared& shared, uint64_t number);
    AppWindow(const AppWindow&) = delete; // its widgets refer to it
    AppWindow& operator=(const AppWindow&) = delete;

    const platform::Window& window() const
    {
        return systemWindow;
    }
    uint64_t number() const
    {
        return ownNumber;
    }
    bool isMain() const
    {
        return ownNumber == shared.workspace.mainWindow();
    }
    editor::WindowSize size() const; // as it's to be made the next time
    void resize(const editor::WindowSize& size); // unless it's maximized
    bool hasDrawn() const // so it can be seen, and have a message box
    {
        return drawn;
    }
    bool hasSystemFocus() const
    {
        return focused;
    }
    void raise()
    {
        systemWindow.raise();
    }

    // --- Keeping up ---
    // Brings it in line with the workspace: panes and tabs, title and status
    // line. If the window is gone from there, it's closed: from then on it
    // does nothing any more, and is to be destroyed (but not while one of
    // its own events is being handled).
    void refresh();
    bool isClosed() const
    {
        return closed;
    }
    void applySettings();   // and the theme
    void restartBlink();    // shows the caret
    void updateInputArea(); // tells the input method where the caret is

    // --- Events and commands ---
    void handleEvent(const platform::Event& event);
    void runCommand(std::string_view name);
    // Opens a menu there, for the widget that has the focus.
    void openContextMenu(const editor::Menu& contents, float x, float y);
    // Opens a box to pick something from the list, instead of the one that's
    // open, if any. `showCommand` is the command that did it.
    void openPicker(std::shared_ptr<editor::PickerList> list, std::string_view showCommand,
                    std::function<void(const std::string& choice)> picked);

    // --- A tab dragged between windows (CarriedTab.h) ---
    // Has the system carry this window, from a drag of its tab that began in
    // `from`, `grabbedAt` from the tab's left end. False if it can't.
    bool carryFrom(const AppWindow& from, float grabbedAt);
    void setInvisible(bool on);
    // For the window it's over: see ui::Tree.
    bool visit(const ui::Drag& drag, float x, float y)
    {
        return tree.visit(drag, x, y);
    }
    void endVisit()
    {
        tree.endVisit();
    }
    bool dropVisitor()
    {
        return tree.dropVisitor();
    }

    // --- Drawing ---
    // What there is to do next: a frame, the caret's blink, or telling the
    // widgets that the pointer rests.
    struct Step
    {
        Clock::time_point due;
        // When it's done at the latest, if other windows leave it alone.
        // Later than `due` for a wait: something else that has to happen
        // before then should go first.
        Clock::time_point over;
    };
    std::optional<Step> nextStep(); // nothing if there's nothing to come
    // Does it, if its time has come. Never waits long, as other windows
    // may be due too.
    Result<void> step();

private:
    AppWindow(Shared& shared, uint64_t number, platform::Window window,
              std::unique_ptr<render::WindowRenderer> windowRenderer);

    std::unique_ptr<ui::Widget> makeWidgets(); // and sets the pointers to them
    void handleKeyDown(const platform::Event& event);
    void followCtrl(const platform::Modifiers& modifiers);
    void cancelSequence();
    void showPalette();
    void closePicker();
    void openMenu(size_t index);
    void showMenu(std::vector<editor::MenuRow> rows, const ui::Rect& anchor);
    void closeMenu();
    void zoomByWheel(float notches);
    float scale() const; // the display's, and the zoom
    editor::TextField* focusedField() const; // the picker's or a panel's, or null
    void updateFrame();
    void showStart(bool on);
    void listStart();
    void showCaret(bool on);
    bool caretBlinks() const;
    bool visible() const;
    const editor::Tab* shownFile() const;
    void waitForWindow();
    Result<void> draw();

    Shared& shared;
    const uint64_t ownNumber;
    platform::Window systemWindow;
    std::unique_ptr<render::WindowRenderer> windowRenderer; // goes before the window
    render::DrawList drawList;

    // Owned by the tree.
    editor::WindowFrame* windowFrame = nullptr;
    editor::TitleBar* titleBar = nullptr;
    ui::Box* body = nullptr; // has the panes or the start screen in it
    editor::PaneArea* panes = nullptr;
    editor::StartScreen* start = nullptr;
    std::unique_ptr<ui::Widget> notShown; // the other one
    editor::StatusLine* status = nullptr;
    editor::NoticeView* noticeView = nullptr;
    ui::Tree tree;
    editor::Picker* picker = nullptr; // the palette, say, while it's open
    editor::MenuPopup* menu = nullptr; // the same

    ui::KeySequence keySequence;
    // A key that was used up by a shortcut may also arrive as typed text
    // (the S of "Ctrl+K S"): that must not end up in the file. Only until
    // the key is released, as text from an input method comes without one.
    bool ignoreText = false;

    platform::PixelSize normalSize; // logical, while it isn't maximized
    bool drawn = false;
    bool closed = false;
    bool focused = false; // has the keyboard, says the system
    bool minimized = false;
    bool roundCorners = false; // drawn by us, that is
    bool hidden = false; // on another desktop, for example
    bool invisible = false; // while its tab is over another window
    // Each file it shows, and which version of its text, colors and problems. An
    // edit in another window can change them.
    std::vector<std::array<uint64_t, 4>> shownVersions;
    uint64_t shownRename = 0; // its changeCount()
    uint64_t shownNotices = 0; // their version; 0 for none

    bool ctrlHeld = false;
    float zoomNotches = 0; // of the wheel, that aren't a whole step yet

    bool caretOn = true;
    Clock::time_point nextBlink;
    std::optional<Clock::time_point> pointerRests; // unless it moves before that

    // The next frame. First it waits for the window to take one, from
    // `waitFrom`; that gives `frameStart`, when it's drawn.
    render::FramePacer pacer;
    std::optional<Clock::time_point> wantedSince; // a redraw, that is
    Clock::time_point waitFrom;
    std::optional<Clock::time_point> waitBegan;
    std::optional<Clock::time_point> frameStart;
    Clock::time_point drawOnUntil;
};

} // namespace osmium::app
