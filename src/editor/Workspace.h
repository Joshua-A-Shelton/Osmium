#pragma once

// What's open and where (spec §10.5): the files, the windows, and the panes
// in them with their tabs. A file may be open in several tabs, each with its
// own TextState; it's closed when its last tab goes.
//
// The first window is the main one: it's always there, and with no files
// open it has one pane, without tabs. The others are document windows, which
// go when their last tab does. A pane doesn't know which window it's in.
//
// One pane has the focus, and commands go to its active tab. The window it's
// in is the focused one, here at least: the system may take a moment to
// follow, or refuse.
//
// A tab holds a file or a **panel** (the file tree, say), of which there's
// one of each kind at most (spec §10.6). A panel is hidden rather than
// closed, and comes back where it was. A pane with only panels isn't for
// files: they open elsewhere, and the main window always keeps a pane for
// them, even an empty one.
//
// Loading, saving and asking about unsaved changes are the FileSession's.
// There are no widgets here: PaneArea shows the panes.

#include "editor/FileSession.h"
#include "editor/PaneLayout.h"
#include "editor/SavedSession.h"
#include "editor/TextState.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <variant>
#include <vector>

namespace osmium::editor {

// A file as one tab shows it.
struct FileView
{
    FileSession::File& file;
    TextState state;
};

struct Tab
{
    uint64_t number; // never used again for another tab or pane
    std::variant<FileView, PanelKind> content;

    FileView* view() // null for a panel
    {
        return std::get_if<FileView>(&content);
    }
    const FileView* view() const
    {
        return std::get_if<FileView>(&content);
    }
    const PanelKind* panel() const // null for a file
    {
        return std::get_if<PanelKind>(&content);
    }
};

struct Pane
{
    uint64_t number = 0;
    std::vector<std::unique_ptr<Tab>> tabs; // in the order they're shown
    uint64_t active = 0;                    // the tab that's shown, or 0 if there are none
    std::vector<uint64_t> recent;           // every tab, most recently active first

    Tab* find(uint64_t tab) const;
    Tab* activeTab() const
    {
        return find(active);
    }
    bool hasOnlyPanels() const; // and at least one
};

// A window, as far as the model goes: how its area is divided among panes.
struct DocumentArea
{
    uint64_t number = 0; // never used again for another window, pane or tab
    PaneLayout layout;
    WindowSize size; // as the app last said, or as it's to be when it's made
};

class Workspace
{
public:
    struct Host
    {
        // As in FileSession::Host. The file asked about is in the active
        // tab, so the user can see it.
        std::function<void(FileSession::Job)> runInBackground;
        std::function<UnsavedChoice(const std::filesystem::path&)> askUnsaved;
        std::function<bool(const std::filesystem::path&)> askOverwrite;
        std::function<void(const std::filesystem::path&)> saved;
        std::function<void()> watch;
        // Another tab is the active one of the focused pane, or none is.
        // Called after `changed`.
        std::function<void()> activeChanged;
        // The windows, panes, tabs, files or the message changed. Whatever
        // shows a tab that isn't there any more must let go of it now.
        std::function<void()> changed;
    };

    Workspace(Host host, size_t tabWidth);
    Workspace(const Workspace&) = delete; // the FileSession refers back to it
    Workspace& operator=(const Workspace&) = delete;

    // Opening (which ends in a tab here), saving, messages and quitting.
    FileSession& files()
    {
        return session;
    }
    const FileSession& files() const
    {
        return session;
    }

    // --- Remembering it ---
    void setWindowSize(uint64_t window, const WindowSize& size); // nothing is done with it here
    // What's open, and where.
    SavedSession saved() const;
    // Text to bring back, that wasn't saved when Osmium ended.
    struct Unsaved
    {
        std::filesystem::path file;
        std::function<Result<FileSession::UnsavedText>()> read; // on a worker
    };
    // Opens the files of `session`, and once they're loaded, puts everything
    // where it was; without one, everything stays where it is. Files that are
    // gone are left out. What's open by then stays open, and in front. `done`
    // is called at the end, unless closeAllFiles() is first: then nothing of
    // this happens.
    void restore(std::optional<SavedSession> session, std::vector<Unsaved> unsaved, std::function<void()> done);

    // --- Windows ---
    std::span<const std::unique_ptr<DocumentArea>> windows() const // the main one first
    {
        return windowList;
    }
    uint64_t mainWindow() const
    {
        return windowList.front()->number;
    }
    const DocumentArea* findWindow(uint64_t number) const; // null if it's gone
    uint64_t focusedWindow() const;
    // Gives the focus to the pane that had it last in that window.
    void focusWindow(uint64_t number);
    // Closes a document window with all its tabs, once the changes in files
    // that are open nowhere else are saved or discarded. Not the main one.
    void closeWindow(uint64_t number);
    // Puts a document window's tabs in the main one instead, for when it
    // can't be shown.
    void mergeIntoMain(uint64_t number);

    // --- Panes ---
    std::span<const std::unique_ptr<Pane>> panes() const // in no particular order
    {
        return paneList;
    }
    const PaneLayout& layout(uint64_t window) const // of a window that's there
    {
        return findWindow(window)->layout;
    }
    Pane* findPane(uint64_t number) const;
    Pane& focusedPane() const;
    // The one that has the focus in that window, or would.
    Pane& focusedPane(uint64_t window) const;
    // The focused pane's active tab: null if nothing is open.
    Tab* activeTab() const
    {
        return focusedPane().activeTab();
    }
    // What commands about a file are for: the active tab, or if that's a
    // panel, the file that was active last. Null if there's none.
    Tab* fileTab() const;
    void focusPane(uint64_t number);
    // To the pane on that side, in the same window; if several touch this one, the one that had
    // the focus last.
    void focusSide(Side side);
    // A new pane on that side of the focused one, with the same file at the
    // same place. It gets the focus. Not for a panel.
    void split(Side side);
    void moveDivider(uint64_t window, const PaneLayout::DividerPlace& divider, float before, PaneLayout::Units units);
    void evenOut(uint64_t window, PaneLayout::Divider divider);

    // --- Tabs ---
    Tab* findTab(uint64_t number) const; // null if it's gone
    // Makes a tab active, and focuses its pane.
    void activate(uint64_t tab);
    // Goes through the focused pane's tabs by how recently they were active
    // (Ctrl+Tab): forward to older ones, or back. The order stays as it was
    // until finishSwitch() (Ctrl released), so repeating goes further back.
    void switchRecent(bool forward);
    void finishSwitch();
    // Moves the active tab to the pane on that side (as focusSide chooses
    // it), or to a new one there if there's none.
    void moveTab(Side side);
    // Moves any tab, and makes it active: in front of the tab at `index` in
    // that pane, which may be the one it's in, or last if there's none.
    void moveTabTo(uint64_t tab, uint64_t pane, size_t index);
    // Moves any tab to a new pane, on that side of this one.
    void moveTabBeside(uint64_t tab, uint64_t pane, Side side);
    // Moves a tab to a document window of its own. Does nothing if it's alone
    // in one already.
    void moveTabToNewWindow(uint64_t tab);
    // Moves the active tab to the next window, last in its focused pane.
    void moveTabToNextWindow();
    // Closes a tab. If it's the last one on its file, the file is closed
    // too: only once its changes are saved or discarded. A panel is hidden.
    void closeTab(uint64_t tab);
    // Closes all files, without asking. Panels stay.
    void closeAllFiles();
    // A file or folder was deleted here: closes the files there that have
    // nothing unsaved. The others are the only copy now.
    void closeDeleted(const std::filesystem::path& path);

    // --- Panels ---
    Tab* findPanel(PanelKind panel) const; // null while it's hidden
    // Shows a panel where it was; the first time, as a tab beside another
    // one. If that place is gone, it's at the left of the main window. The focus stays, unless it's in the same pane.
    void showPanel(PanelKind panel);
    void hidePanel(PanelKind panel);
    // Hides it if it can be seen, and shows it if not.
    void togglePanel(PanelKind panel);
    void focusPanel(PanelKind panel); // and shows it
    // From a panel back to the file that was active last.
    void focusFiles();

private:
    void arrange(const SavedSession& saved, const std::map<std::filesystem::path, uint64_t>& files);
    std::unique_ptr<Tab> makeTab(FileSession::File& file);
    void fileOpened(uint64_t file); // gets its first tab
    void showFile(uint64_t file);   // in the tab most recently used for it
    Pane* paneOf(uint64_t tab) const;
    DocumentArea& windowOf(uint64_t pane) const;
    std::vector<uint64_t> filesOnlyIn(uint64_t window) const;
    Pane& addPaneWithNumber(uint64_t number); // that a layout has already
    Pane* neighbor(Side side) const; // of the focused pane, or null
    Pane& addPane(uint64_t beside, Side side); // without the focus
    static std::unique_ptr<Tab> takeOut(Pane& pane, uint64_t tab); // which may leave it empty: see tidy()
    static void append(Pane& pane, std::unique_ptr<Tab> tab); // not active, unless it's the only one
    void closePane(uint64_t pane, bool keepPlace); // and its window, if it was the only one
    // After tabs have moved: closes empty panes, but sees to it that the main
    // window has one for files; and tells the layouts which have only panels.
    void tidy();
    Pane& mainFilePane() const; // the main window's most recently used one
    void setFocused(uint64_t pane);
    void removeTab(uint64_t tab);
    void removeTabsOf(const std::function<bool(const FileSession::File&)>& which);
    // Tells the host, once everything is in its new state.
    void notify();

    Host host;
    FileSession session; // before the panes: their tabs refer to its files
    uint64_t lastNumber = 0;
    std::vector<std::unique_ptr<Pane>> paneList;
    std::vector<uint64_t> recentPanes; // every pane, the focused one first
    std::vector<std::unique_ptr<DocumentArea>> windowList;
    uint64_t toldActive = 0; // the active tab, as the host knows it
    uint64_t lastFileTab = 0; // the active one, unless that's a panel
    PanelPlace placeBesidePanels(PanelKind panel) const;
    std::map<PanelKind, PanelPlace> panelPlaces; // of the hidden ones that have been shown
};

} // namespace osmium::editor
