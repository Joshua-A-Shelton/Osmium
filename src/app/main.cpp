// Osmium's entry point: what all windows share, and the main loop (spec
// §6.2). The loop sleeps until an event arrives and draws a window only when
// something in it changed, so an idle editor uses no CPU and no GPU (spec
// §1).
//
// The files, tabs, panes and windows are the editor::Workspace's. Each of its
// windows is shown by an AppWindow, which is made when the workspace gets a
// new one, and destroyed when it's gone from there. Shortcuts run commands by
// name (editor/Commands.h): the focused widget is asked to carry one out,
// then its parents and its window, and what's left is done here.

#include "app/AppWindow.h"
#include "app/CarriedTab.h"
#include "buffer/TextSearch.h"
#include "core/File.h"
#include "core/FileLock.h"
#include "core/Log.h"
#include "core/WorkerPool.h"
#include "editor/ButtonImages.h"
#include "editor/DefinitionList.h"
#include "editor/DesktopTheme.h"
#include "editor/EncodingList.h"
#include "editor/FileTreeView.h"
#include "editor/FolderReplace.h"
#include "editor/FolderSearch.h"
#include "editor/Fonts.h"
#include "editor/Highlighting.h"
#include "editor/IndentationList.h"
#include "editor/LanguageServers.h"
#include "editor/Notices.h"
#include "editor/PanelWidgets.h"
#include "editor/PlaceHistory.h"
#include "editor/Plugins.h"
#include "editor/ProblemList.h"
#include "editor/PluginsView.h"
#include "editor/ProblemsView.h"
#include "editor/QuickOpen.h"
#include "editor/ReferenceList.h"
#include "editor/ReferencesView.h"
#include "editor/RecentFolders.h"
#include "editor/Rename.h"
#include "editor/SearchView.h"
#include "editor/SessionStore.h"
#include "editor/TextPainter.h"
#include "editor/UnsavedBackup.h"
#include "editor/UserFiles.h"
#include "editor/Workspace.h"
#include "platform/Platform.h"
#include "project/FolderWatcher.h"
#include "project/Project.h"
#include "project/Trash.h"
#include "render/Renderer.h"
#include "text/Font.h"

#include <slag/native/D3D12Agility.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <functional>
#include <iterator>
#include <map>
#include <span>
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
using app::AppWindow;

// With less than this to go, the loop sleeps until the exact time instead of
// waiting for events, which can end a little late.
constexpr std::chrono::milliseconds exactSleep{3};
// A match that was found is looked for again: this far beyond its line, bytes.
constexpr size_t longestMatch = 64 * 1024;
// How long after a change the folder's session is written, for the case that
// Osmium doesn't end as it should.
constexpr std::chrono::seconds sessionDelay{5};
constexpr std::chrono::seconds zoomDelay(1); // after the last change, until it's saved

// A file's contents, or nothing if it can't be read.
std::string textOf(const std::filesystem::path& path)
{
    Result<std::vector<std::byte>> file = readFile(path);
    return file ? std::string(reinterpret_cast<const char*>(file->data()), file->size()) : std::string();
}

// The title bar's buttons, in the desktop's order. KDE and others keep it
// in GTK's settings; without those it's the usual one.
editor::ButtonLayout desktopButtons()
{
    std::filesystem::path config = platform::configFolder();
    return editor::readButtonLayout(config.empty() ? "" : textOf(config.parent_path() / "gtk-3.0" / "settings.ini"));
}

// In one way of writing it: absolute, without "." and "..", or a slash at the
// end of a folder.
std::filesystem::path cleanPath(const std::filesystem::path& path)
{
    std::error_code error;
    std::filesystem::path absolute = std::filesystem::absolute(path, error);
    std::filesystem::path clean = (error ? path : absolute).lexically_normal();
    return !clean.has_filename() && clean.has_relative_path() ? clean.parent_path() : clean;
}

// A file or folder in one that may be empty, as the system doesn't give it.
std::filesystem::path inside(const std::filesystem::path& folder, std::string_view name)
{
    return folder.empty() ? folder : folder / name;
}

// `toOpen`: files, and a folder, to start with.
int run(render::BlendSpace blendSpace, std::span<const std::filesystem::path> toOpen)
{
    // The bundled font, read from the source tree for now (installing
    // assets next to the executable comes with packaging).
    Result<text::Font> font = text::Font::loadFile(OSMIUM_ASSETS_DIR "/fonts/JetBrainsMono-Regular.ttf");
    if (!font)
    {
        logError("{}", font.error().message);
        return EXIT_FAILURE;
    }
    Result<std::unique_ptr<render::Renderer>> renderer = render::Renderer::create();
    if (!renderer)
    {
        logError("{}", renderer.error().message);
        return EXIT_FAILURE;
    }
    (*renderer)->setBlendSpace(blendSpace);

    editor::Fonts fonts(std::move(*font), platform::fontFolders());

    // The user's settings, theme and shortcuts. Mistakes in them are shown
    // once there's a status line.
    editor::UserFiles userFiles(platform::configFolder());
    // The desktop's own colors and buttons, on KDE. Used if the theme is to
    // be the desktop's.
    const std::filesystem::path kdeFolder = platform::kdeConfigFolder();
    std::string colorScheme;
    editor::ButtonImages buttonImages(**renderer);
    auto readColors = [&] { // false if they're the same as before
        std::string before = kdeFolder.empty() ? "" : std::exchange(colorScheme, textOf(kdeFolder / "kdeglobals"));
        return colorScheme != before;
    };
    auto readButtons = [&] {
        return buttonImages.load(userFiles.showsDesktopTheme() ? kdeFolder / "gtk-3.0" / "assets" : std::filesystem::path());
    };
    readColors();
    userFiles.setDesktopTheme(editor::readColorScheme(colorScheme));
    std::vector<std::string> startProblems = userFiles.setSystemDark(platform::systemPrefersDark());
    for (auto load : {&editor::UserFiles::loadSettings, &editor::UserFiles::loadKeys, &editor::UserFiles::loadLanguages})
    {
        std::ranges::move((userFiles.*load)(), std::back_inserter(startProblems));
    }
    readButtons();

    // The painters own the glyph caches and their textures. The first is for
    // all but files' text.
    auto loadFonts = [&](bool& isNew) {
        std::vector<std::string> names = platform::interfaceFonts();
        if (!kdeFolder.empty())
        {
            names.insert(names.begin(), editor::readDesktopFont(colorScheme));
        }
        return fonts.load(userFiles.settings(), names, isNew);
    };
    bool isNewFont = false;
    std::ranges::move(loadFonts(isNewFont), std::back_inserter(startProblems));
    editor::TextPainter painter(fonts.interfaceFace(), editor::TextPainter::Spacing::Natural, **renderer);
    editor::TextPainter textPainter(fonts.textFace(), editor::TextPainter::Spacing::Columns, **renderer);

    // The open files, and the windows, panes and tabs they're in. Jobs run
    // on the pool, and what they return comes back to the main thread. (Not
    // after the loop has stopped: results posted then never run.)
    bool running = true;
    using Clock = AppWindow::Clock;
    std::function<void(std::function<std::function<void()>()>)> runInBackground;
    std::function<void(const std::string&)> tellProblem;

    // What's remembered between runs. (Before the pool, whose jobs end first.)
    const std::filesystem::path stateFolder = platform::stateFolder();
    const std::filesystem::path unsavedFolder = stateFolder.empty() ? stateFolder : stateFolder / "unsaved";
    editor::SessionStore store(stateFolder);
    std::optional<FileLock> folderLock; // without it, the folder's session is another Osmium's
    std::optional<Clock::time_point> sessionDue;
    editor::Zoom zoom = store.zoom();
    std::optional<Clock::time_point> zoomDue; // to be saved
    std::optional<bool> minimap; // switched on or off, which counts until the settings are saved
    int restoring = 0; // until it's 0, there's no whole session to save
    editor::UnsavedBackup backup(
        {
            .runInBackground = [&](editor::UnsavedBackup::Job job) { runInBackground(std::move(job)); },
            .failed = [&](const std::string& message) { tellProblem(message); },
        },
        unsavedFolder);
    WorkerPool pool;
    std::vector<std::unique_ptr<AppWindow>> windows; // the main one first
    std::function<void(const std::filesystem::path&)> reloadUserFile; // these are set below
    std::function<void(const std::filesystem::path&)> tellSaved = [](const std::filesystem::path&) {};
    std::function<void()> changed;
    std::function<void()> watchFolders;
    std::function<void()> desktopChanged;
    std::function<void()> stopNaming;
    std::function<void()> fileInFront;
    std::function<void()> searchOpenFiles = [] {};
    std::function<void()> openFilesChanged = [] {};
    std::function<void()> updateColors = [] {};
    std::function<void()> updateProblems = [] {};
    std::function<void()> updateRename = [] {};
    std::function<void()> cancelRename = [] {};
    auto refreshShown = [&] {
        updateRename();
        updateColors();
        updateProblems();
        for (const std::unique_ptr<AppWindow>& window : windows)
        {
            window->refresh();
        }
    };
    auto refreshWindows = [&] {
        refreshShown();
        searchOpenFiles(); // they may have been edited
        openFilesChanged();
    };
    // The window that shows the workspace's focused one. (The main one, if
    // that's still to be made.)
    std::function<AppWindow&()> focusedWindow;
    runInBackground = [&](std::function<std::function<void()>()> job) {
        pool.submit([job = std::move(job)] { platform::postToMainThread(job()); });
    };
    editor::Workspace workspace(
        {
            .runInBackground = runInBackground,
            .askUnsaved =
                [&](const std::filesystem::path& path) {
                    std::array<std::string, 3> buttons = {"Save", "Don't Save", "Cancel"};
                    size_t choice = platform::showMessageBox(
                        focusedWindow().window(), "Unsaved changes",
                        std::format("Save the changes to {}?", pathText(path.filename())), buttons, 0, 2);
                    return choice == 0   ? editor::UnsavedChoice::Save
                           : choice == 1 ? editor::UnsavedChoice::Discard
                                         : editor::UnsavedChoice::Cancel;
                },
            .askOverwrite =
                [&](const std::filesystem::path& path) {
                    std::array<std::string, 2> buttons = {"Overwrite", "Cancel"};
                    return platform::showMessageBox(
                               focusedWindow().window(), "Changed on disk",
                               std::format("{} was changed by another program. Overwrite it with your version?",
                                           pathText(path.filename())),
                               buttons, 1, 1) == 0;
                },
            .saved =
                [&](const std::filesystem::path& path) {
                    reloadUserFile(path);
                    tellSaved(path);
                },
            .watch = [&] { watchFolders(); },
            .activeChanged =
                [&] {
                    stopNaming(); // it was in the panel that was active, if any
                    cancelRename(); // the same with a text
                    fileInFront();
                    changed();
                },
            .changed = refreshWindows,
        },
        userFiles.settings().tabWidth);
    editor::FileSession& session = workspace.files();
    session.setInsertSpaces(userFiles.settings().insertSpaces);
    editor::Highlighting highlighting({.runInBackground = runInBackground, .changed = refreshShown}, session,
                                      userFiles.languages());
    updateColors = [&] { highlighting.update(); };
    tellProblem = [&](const std::string& message) { session.showMessage(message, true); };

    // What language servers have found, and notifications.
    editor::Notices notices;
    editor::ProblemList problemList(session);
    editor::ProblemsView* problemsView = nullptr;
    // Where a name is used. The panel's rows move along with edits.
    editor::ReferencesView* referencesView = nullptr;
    editor::ReferenceList references(
        {
            .runInBackground = runInBackground,
            .changed = [&] { referencesView->listChanged(); },
        },
        session);
    std::function<void()> askReferencesAgain;
    updateProblems = [&] {
        problemList.update();
        if (problemsView && problemList.rowCount() > 0) // an edit moves them
        {
            problemsView->requestRedraw();
        }
        if (references.update())
        {
            referencesView->listChanged();
        }
    };
    auto notify = [&](editor::Notice notice) {
        notices.add(std::move(notice), Clock::now());
        refreshShown();
    };
    auto withdraw = [&](const std::string& about) {
        notices.closeAbout(about);
        refreshShown();
    };
    // Not in refreshShown(), as that's called by what a server has to say.
    editor::LanguageServers servers(
        {
            .toMainThread = [](std::function<void()> task) { platform::postToMainThread(std::move(task)); },
            .runInBackground = runInBackground,
            .now = [] { return Clock::now(); },
            .changed = refreshShown,
            .watch = [&] { watchFolders(); },
            .tell = [&](const std::string& message) { session.showMessage(message); },
            .notify = notify,
            .withdraw = withdraw,
            .indexed = [&] { platform::postToMainThread([&] { askReferencesAgain(); }); },
        },
        session, userFiles.languages());
    std::function<void(const std::vector<std::string>&)> reportProblems; // set below
    editor::PluginsView* pluginsView = nullptr;
    editor::Plugins plugins(
        {
            .toMainThread = [](std::function<void()> task) { platform::postToMainThread(std::move(task)); },
            .now = [] { return Clock::now(); },
            .notify = notify,
            .withdraw = withdraw,
            .commandsChanged = [&] { reportProblems(userFiles.setPluginCommands(plugins.commands())); },
            .settingsChanged =
                [&] {
                    reportProblems(userFiles.setPluginSettings(plugins.settings()));
                    plugins.setValues(userFiles.pluginValues());
                },
            .changed =
                [&] {
                    if (pluginsView)
                    {
                        pluginsView->listChanged();
                    }
                },
            .watch = [&] { platform::postToMainThread([&] { watchFolders(); }); },
            .copy =
                [&](const std::string& text) {
                    if (Result<void> copied = platform::setClipboardText(text); !copied)
                    {
                        session.showMessage(sentence(copied.error().message), true);
                    }
                },
            .openPage =
                [&](const std::string& page) {
                    if (Result<void> opened = platform::openPage(page); !opened)
                    {
                        session.showMessage(sentence(opened.error().message), true);
                    }
                },
        },
        {
            .program = pathFromText(OSMIUM_PLUGIN_HOST),
            .folder = inside(platform::dataFolder(), "plugins"),
            .memory = inside(platform::stateFolder(), "plugins.json"),
        },
        editor::dotNetAdvice());
    auto applyServerSettings = [&] {
        servers.setEnabled(userFiles.settings().languageServers);
        servers.setBuildFolder(pathFromText(userFiles.settings().buildFolder));
    };
    openFilesChanged = [&] {
        servers.update();
        backup.update(session.files(), Clock::now());
        sessionDue = sessionDue.value_or(Clock::now() + sessionDelay);
    };
    focusedWindow = [&]() -> AppWindow& {
        auto found = std::ranges::find(windows, workspace.focusedWindow(), &AppWindow::number);
        return found != windows.end() ? **found : *windows.front();
    };

    editor::PlaceHistory places(workspace);

    // After a command that moved a cursor or edited: show the caret, and
    // bring everything around the text up to date.
    changed = [&] {
        if (restoring == 0) // else it's the session that did it, not the user
        {
            session.clearMessage();
        }
        places.update();
        refreshWindows();
        focusedWindow().restartBlink();
        focusedWindow().updateInputArea();
    };

    // Opens a file and goes to a place in it, which `select` does once it's
    // there.
    auto goTo = [&](const std::filesystem::path& file, editor::FileSession::OpenAs how,
                    std::function<void(editor::TextState& state)> select) {
        places.expect(file);
        session.open(
            file,
            [&, select = std::move(select)](uint64_t number) {
                editor::Tab* tab = workspace.activeTab();
                if (!tab || !tab->view() || tab->view()->file.number != number)
                {
                    return;
                }
                editor::TextState& state = tab->view()->state;
                select(state);
                state.reveal = true;
                state.jump = editor::Jump::Yes;
                changed();
            },
            how);
    };

    editor::QuickOpen quickOpen({
        .runInBackground = runInBackground,
        .tell = [&](const std::string& message) { session.showMessage(message); },
        .userIgnoreFile = platform::gitIgnoreFile(),
    });

    // Finding, in a file and in all of the folder's.
    editor::FindSettings findSettings;
    editor::SearchView* searchView = nullptr;
    editor::FolderSearch folderSearch(
        {
            .runInBackground = runInBackground,
            .changed = [&] { searchView->searchChanged(); },
            .userIgnoreFile = platform::gitIgnoreFile(),
            .workers = std::max<size_t>(pool.threadCount(), 2) - 1, // one stays free, for opening files
        },
        session);
    searchOpenFiles = [&] { folderSearch.update(); };
    // After Osmium has changed files, open and closed ones.
    auto searchAgain = [&] {
        folderSearch.listAgain();
        folderSearch.start();
    };
    auto changedOnDisk = [&](const std::filesystem::path& file, const std::vector<editor::ReplacedText>& edits) {
        references.changedOnDisk(file, edits);
    };
    editor::FolderReplace folderReplace(
        {
            .ask =
                [&](const std::string& question) {
                    std::array<std::string, 2> buttons = {"Replace", "Cancel"};
                    return platform::showMessageBox(
                               focusedWindow().window(), "Replace in files",
                               question + " Files that aren't open are changed on disk at once.", buttons, 0, 1) == 0;
                },
            .done = searchAgain,
            .changedOnDisk = changedOnDisk,
        },
        session);

    // The folder that's open, and the panel that shows it.
    using editor::PanelKind;
    editor::PanelWidgets panels;
    editor::FileTreeView* fileTree = nullptr;
    auto askDelete = [&](const std::filesystem::path& path) {
        std::array<std::string, 2> buttons = {"Delete for Good", "Cancel"};
        return platform::showMessageBox(focusedWindow().window(), "Delete",
                                        std::format("There's no {} for {}. Delete it for good?", project::trashName,
                                                    pathText(path.filename())),
                                        buttons, 1, 1) == 0;
    };
    project::Project project({
        .runInBackground = runInBackground,
        .changed = [&] { fileTree->projectChanged(); },
        .failed = [&](const std::string& message) { session.showMessage(sentence(message), true); },
        .watch = [&] { watchFolders(); },
        .changeOnDisk = [&](project::Project::Job job) { session.changeOnDisk(std::move(job)); },
        .created = [&](const std::filesystem::path& file) { session.open(file); },
        .renamed =
            [&](const std::filesystem::path& from, const std::filesystem::path& to) {
                session.renamed(from, to);
                quickOpen.renamed(from, to);
                folderSearch.listAgain();
            },
        .deleted =
            [&](const std::filesystem::path& path, bool forGood) {
                workspace.closeDeleted(path);
                std::string name = pathText(path.filename());
                session.showMessage(forGood ? std::format("Deleted {}", name)
                                            : std::format("Moved {} to the {}", name, project::trashName));
            },
        .askDelete = askDelete,
        .userIgnoreFile = platform::gitIgnoreFile(),
    });

    stopNaming = [&] { project.stopNaming(); };

    // The file the user is looking at, or was before going to a panel.
    auto currentFile = [&] {
        const editor::Tab* tab = workspace.fileTab();
        return tab ? tab->view()->file.buffer.path() : std::filesystem::path();
    };
    fileInFront = [&] {
        if (std::filesystem::path file = currentFile(); !file.empty())
        {
            quickOpen.wasInFront(file);
        }
    };

    // Changes on disk, in the expanded folders and those of open files. The
    // watcher reports on its own thread. Without one, everything else works.
    Result<std::unique_ptr<project::FolderWatcher>> watcher =
        project::FolderWatcher::create([&](std::vector<project::FolderChange> changes) {
            platform::postToMainThread([&, changes = std::move(changes)] {
                watchFolders(); // first, as one may have been deleted and made again
                project.foldersChanged(changes);
                std::vector<std::filesystem::path> folders;
                for (const project::FolderChange& change : changes)
                {
                    folders.push_back(change.folder);
                }
                session.foldersChanged(folders);
                servers.foldersChanged(folders);
                plugins.foldersChanged(folders);
                if (!kdeFolder.empty() &&
                    std::ranges::any_of(folders, [&](const auto& folder) { return isWithin(folder, kdeFolder); }))
                {
                    desktopChanged();
                }
            });
        });
    if (!watcher)
    {
        logWarning("{}", watcher.error().message);
    }
    watchFolders = [&] {
        if (watcher)
        {
            std::vector<std::filesystem::path> folders = project.foldersToWatch();
            std::ranges::move(session.foldersToWatch(), std::back_inserter(folders));
            std::ranges::move(servers.foldersToWatch(), std::back_inserter(folders));
            std::ranges::move(plugins.foldersToWatch(), std::back_inserter(folders));
            if (!kdeFolder.empty())
            {
                folders.insert(folders.end(),
                               {kdeFolder, kdeFolder / "gtk-3.0", kdeFolder / "gtk-3.0" / "assets"});
            }
            (*watcher)->setFolders(folders, project.tree() ? project.tree()->folder() : std::filesystem::path());
        }
    };

    // --- Sessions (spec §10.7) ---
    auto saveSession = [&](bool atOnce) {
        sessionDue.reset();
        if (!project.tree() || !folderLock || restoring > 0)
        {
            return;
        }
        for (const std::unique_ptr<AppWindow>& window : windows)
        {
            workspace.setWindowSize(window->number(), window->size());
        }
        editor::SavedSession saved = workspace.saved();
        saved.expandedFolders = project.expandedFolders();
        std::function<void()> write = store.save(project.tree()->folder(), saved);
        if (write && atOnce)
        {
            write();
        }
        else if (write)
        {
            pool.submit(std::move(write));
        }
    };
    // Opens what `saved` has, and the unsaved text that a crash left of this
    // folder (or empty, of files without one), if the user wants it.
    auto restore = [&](std::optional<editor::SavedSession> saved, const std::filesystem::path& folder) {
        using editor::UnsavedBackup;
        auto leftovers = std::make_shared<std::vector<UnsavedBackup::Leftover>>(
            UnsavedBackup::ofProject(UnsavedBackup::findLeftovers(unsavedFolder), folder));
        std::vector<editor::Workspace::Unsaved> unsaved;
        std::string names;
        size_t count = 0;
        constexpr size_t mostNames = 5;
        for (const UnsavedBackup::Leftover& leftover : *leftovers)
        {
            for (const UnsavedBackup::Copy& copy : leftover.copies)
            {
                unsaved.push_back({copy.file, [path = copy.path] { return UnsavedBackup::read(path); }});
                names += ++count <= mostNames ? "\n" + pathText(copy.file.filename()) : "";
            }
        }
        if (count > 0)
        {
            names += count > mostNames ? std::format("\nand {} more", count - mostNames) : "";
            std::array<std::string, 2> buttons = {"Restore", "Discard"};
            // Closing the box restores them: that loses nothing.
            size_t choice = platform::showMessageBox(
                focusedWindow().window(), "Unsaved changes",
                "Osmium ended before these changes were saved. Restore them?\n" + names, buttons, 0, 0);
            if (choice != 0)
            {
                for (UnsavedBackup::Leftover& leftover : *leftovers)
                {
                    UnsavedBackup::remove(std::move(leftover));
                }
                leftovers->clear();
                unsaved.clear();
            }
        }
        ++restoring;
        workspace.restore(std::move(saved), std::move(unsaved), [&, leftovers] {
            --restoring;
            backup.update(session.files(), Clock::now()); // before the old copies may go
            for (UnsavedBackup::Leftover& leftover : *leftovers)
            {
                backup.replaces(std::move(leftover));
            }
            leftovers->clear();
            refreshWindows(); // not changed(): there may be a message
            focusedWindow().restartBlink();
            focusedWindow().updateInputArea();
        });
    };
    std::function<void()> settingsChanged; // these are set below
    std::function<void(const std::filesystem::path&)> renameIn;
    bool starting = true; // what it starts with isn't there yet
    auto showsStart = [&] {
        return !starting && !project.tree() && session.files().empty() && !session.isLoading() && restoring == 0 &&
               !workspace.findPanel(PanelKind::Files) && !workspace.findPanel(PanelKind::Search) &&
               !workspace.findPanel(PanelKind::Problems) && !workspace.findPanel(PanelKind::References) &&
               !workspace.findPanel(PanelKind::Plugins);
    };
    auto openFolder = [&](const std::filesystem::path& path) {
        std::filesystem::path folder = cleanPath(path);
        if (project.tree() && project.tree()->folder() == folder)
        {
            workspace.focusPanel(PanelKind::Files);
            return;
        }
        std::error_code ignored;
        if (!std::filesystem::is_directory(folder, ignored))
        {
            store.forget(folder);
            session.showMessage(std::format("There's no folder {} any more", pathText(folder)), true);
            return;
        }
        Result<std::optional<FileLock>> lock = store.lock(folder);
        if (!lock)
        {
            logWarning("{}", lock.error().message);
        }
        else if (!*lock)
        {
            std::array<std::string, 2> buttons = {"Open Anyway", "Cancel"};
            if (platform::showMessageBox(focusedWindow().window(), "Open folder",
                                         std::format("{} is open in another Osmium already. If you open it here too, "
                                                     "its tabs and windows won't be remembered from here.",
                                                     pathText(folder.filename())),
                                         buttons, 1, 1) != 0)
            {
                return;
            }
        }
        // Shared, as it's let go of if the user cancels.
        auto taken = std::make_shared<std::optional<FileLock>>(lock ? std::move(*lock) : std::nullopt);
        auto show = [&, folder, taken] {
            folderLock = std::move(*taken);
            store.opened(folder);
            backup.setProject(folder);
            places.clear();
            references.clear();
            cancelRename();
            renameIn(folder);
            servers.setFolder(folder); // before its settings apply
            std::vector<std::string> problems = userFiles.setProject(folder);
            settingsChanged();
            std::optional<editor::SavedSession> saved = folderLock ? store.load(folder) : std::nullopt;
            bool isNew = !saved;
            if (saved && showsStart())
            {
                windows.front()->resize(saved->windows.front().size);
            }
            project.open(folder, saved ? saved->expandedFolders : std::vector<std::filesystem::path>());
            quickOpen.setFolder(folder);
            folderSearch.setFolder(folder);
            if (isNew)
            {
                workspace.focusPanel(PanelKind::Files);
            }
            restore(std::move(saved), folder);
            reportProblems(problems);
        };
        if (!project.tree())
        {
            show(); // files that are open already may stay
            return;
        }
        session.whenAllHandled([&, show] {
            saveSession(true);
            workspace.closeAllFiles();
            restoring = 0; // what was under way won't happen
            show();
        });
    };
    {
        auto files = std::make_unique<editor::FileTreeView>(painter, userFiles.theme(), project);
        files->setOnOpenFile([&](const std::filesystem::path& path) { session.open(path); });
        files->setOnFocused([&] {
            if (const editor::Tab* tab = workspace.findPanel(PanelKind::Files))
            {
                workspace.activate(tab->number);
            }
        });
        files->setOnLeave([&] { workspace.focusFiles(); });
        files->setOnUsed([&] {
            session.clearMessage();
            refreshWindows();
        });
        files->setOnMenu([&](const editor::Menu& menu, float x, float y) { focusedWindow().openContextMenu(menu, x, y); });
        files->setOnFieldShown([&] {
            refreshWindows(); // which gives it the focus, or gives that back
            focusedWindow().restartBlink();
            focusedWindow().updateInputArea();
        });
        files->setOnFieldEdited(changed);
        files->setOnError([&](const Error& error) { session.showMessage(sentence(error.message), true); });
        fileTree = files.get();
        panels.add(PanelKind::Files, std::move(files));
    }

    // Which list Next Result goes through: the one that was used last.
    PanelKind resultsIn = PanelKind::Search;

    // Goes to the selected line of what was found. F3 goes on from there.
    auto openResult = [&] {
        editor::FolderSearch::Row row = folderSearch.row(folderSearch.selected());
        const editor::FolderSearch::Results& results = folderSearch.results();
        findSettings.query = results.query;
        goTo(results.pathOf(*row.file), editor::FileSession::OpenAs::AsItIs,
             [number = size_t{row.file->lines[*row.line].number}, query = results.query](editor::TextState& state) {
                 // Its first match, if the line is still what it was.
                 const buffer::Rope& text = state.buffer().text();
                 size_t line = std::min(number, text.lineCount() - 1);
                 size_t start = text.lineStart(line);
                 const std::atomic<bool> never = false;
                 std::vector<buffer::TextRange> matches =
                     buffer::findAll(text, query, {start, text.lineEnd(line) + longestMatch}, never, 1).matches;
                 bool isThere = !matches.empty() && matches[0].start <= text.lineEnd(line);
                 !isThere ? state.setCursor(start, false) : state.setSelection(matches[0].start, matches[0].end);
             });
    };
    {
        auto view = std::make_unique<editor::SearchView>(
            painter, userFiles.theme(), folderSearch, folderReplace,
            editor::SearchView::Host{
                .focused =
                    [&] {
                        resultsIn = PanelKind::Search;
                        if (const editor::Tab* tab = workspace.findPanel(PanelKind::Search))
                        {
                            workspace.activate(tab->number);
                        }
                    },
                .leave = [&] { workspace.focusFiles(); },
                .changed = [&] { changed(); },
                .openSelected = openResult,
                .failed = [&](const Error& error) { session.showMessage(sentence(error.message), true); },
            });
        searchView = view.get();
        panels.add(PanelKind::Search, std::move(view));
    }

    // Goes to a problem, and shows its message there.
    auto goToProblem = [&](editor::ProblemList::Place place) {
        const editor::FileSession::File* file = session.find(place.file);
        goTo(file->buffer.path(), editor::FileSession::OpenAs::AsItIs, [offset = place.offset](editor::TextState& state) {
            state.setCursor(offset, false);
            state.tellProblem = true;
        });
    };

    // --- Definitions, and going back ---
    using Definition = editor::LanguageServers::Definition;
    auto openDefinition = [&](const Definition& definition) {
        // Another project's or the system's isn't to be edited by accident.
        bool isForeign = project.tree() && !isWithin(definition.file, project.tree()->folder());
        goTo(definition.file, isForeign ? editor::FileSession::OpenAs::ReadOnly : editor::FileSession::OpenAs::AsItIs,
             [definition](editor::TextState& state) {
                 state.setCursor(lsp::offsetOf(state.buffer().text(), definition.at, definition.encoding), false);
             });
    };
    // Lets the user pick one. What their lines are has to be read first.
    using DefinitionsOf = editor::DefinitionList::Of;
    uint64_t latestChoice = 0;
    auto chooseDefinition = [&](std::vector<Definition> found, DefinitionsOf what) {
        std::map<std::filesystem::path, buffer::Rope> texts; // of open files
        for (const auto& file : session.files())
        {
            texts[file->buffer.path()] = file->buffer.text();
        }
        runInBackground([&, found = std::move(found), texts = std::move(texts), what, number = ++latestChoice,
                         tabWidth = userFiles.settings().tabWidth]() mutable -> std::function<void()> {
            std::vector<editor::DefinitionList::Entry> entries;
            for (const Definition& definition : found)
            {
                if (!texts.contains(definition.file))
                {
                    Result<editor::Document> document = editor::loadDocument(definition.file, tabWidth);
                    texts[definition.file] = document ? document->text : buffer::Rope();
                }
                const buffer::Rope& text = texts[definition.file];
                size_t line = definition.at.line;
                constexpr size_t longest = 500; // more can't be seen
                bool isThere = line < text.lineCount();
                size_t start = isThere ? text.lineStart(line) : 0;
                entries.push_back({definition.file, line,
                                   isThere ? text.text(start, std::min(text.lineEnd(line), start + longest)) : ""});
            }
            return [&, found = std::move(found), entries = std::move(entries), what, number] {
                if (number != latestChoice)
                {
                    return;
                }
                focusedWindow().openPicker(std::make_shared<editor::DefinitionList>(entries, what),
                                           what == DefinitionsOf::Definitions ? "go.definition" : "go.implementations",
                                           [&, found](const std::string& choice) {
                                               openDefinition(found[static_cast<size_t>(std::stoul(choice))]);
                                           });
            };
        });
    };
    // A question about the name at the cursor, whose answer only counts if the
    // user hasn't gone on meanwhile. One at a time.
    editor::LanguageServers::Question nameQuestion = 0;
    auto stillAt = [&](const editor::Tab& tab) {
        const editor::FileView& view = *tab.view();
        return [&, number = tab.number, offset = view.state.primaryCursor().head,
                version = view.file.buffer.version()]() -> const editor::Tab* {
            const editor::Tab* now = workspace.fileTab();
            bool isSame = now && now->number == number && now->view()->state.primaryCursor().head == offset &&
                          now->view()->file.buffer.version() == version;
            return isSame ? now : nullptr;
        };
    };
    auto goToDefinitions = [&](DefinitionsOf what) {
        servers.cancel(std::exchange(nameQuestion, 0));
        ++latestChoice;
        const editor::Tab* tab = workspace.fileTab();
        if (!tab)
        {
            return;
        }
        std::string_view none = what == DefinitionsOf::Definitions ? "No definition was found" : "No implementation was found";
        const editor::FileView& view = *tab->view();
        auto answer = [&, what, none, stillThere = stillAt(*tab)](std::vector<Definition> found) {
            nameQuestion = 0;
            if (!stillThere())
            {
                return;
            }
            if (found.size() > 1)
            {
                chooseDefinition(std::move(found), what);
                return;
            }
            found.empty() ? session.showMessage(std::string(none)) : openDefinition(found.front());
        };
        size_t offset = view.state.primaryCursor().head;
        nameQuestion = what == DefinitionsOf::Definitions
                           ? servers.findDefinition(view.file.buffer, offset, answer)
                           : servers.findImplementations(view.file.buffer, offset, answer);
        if (nameQuestion == 0)
        {
            session.showMessage(std::string(none));
        }
    };
    auto goToDefinition = [&] { goToDefinitions(DefinitionsOf::Definitions); };

    // --- References ---
    // What the list is of, to ask again.
    struct ReferencesOf
    {
        uint64_t file = 0;
        editor::PlaceMark place;
        std::string name;
    };
    ReferencesOf referencesOf;
    editor::LanguageServers::Question againQuestion = 0;
    auto referencesContent = [&](const std::string& name, editor::LanguageServers::References found, bool isPartial) {
        return editor::ReferenceList::Content{
            .name = name,
            .folder = project.tree() ? project.tree()->folder() : std::filesystem::path(),
            .references = std::move(found.found),
            .encoding = found.encoding,
            .isCut = found.isCut,
            .isPartial = isPartial,
        };
    };
    // A new list, which gets the keyboard.
    auto showReferences = [&](editor::ReferenceList::Content content) {
        servers.cancel(std::exchange(againQuestion, 0));
        references.show(std::move(content), false, [&] {
            referencesView->selectFirst();
            workspace.focusPanel(PanelKind::References);
            refreshWindows();
            if (references.isPartial())
            {
                askReferencesAgain(); // the server may be done meanwhile
            }
        });
    };
    auto goToReferences = [&] {
        servers.cancel(std::exchange(nameQuestion, 0));
        ++latestChoice;
        const editor::Tab* tab = workspace.fileTab();
        if (!tab)
        {
            return;
        }
        editor::FileSession::File& file = tab->view()->file;
        size_t offset = tab->view()->state.primaryCursor().head;
        nameQuestion = servers.findReferences(
            file.buffer, offset,
            [&, offset, isPartial = servers.isIndexing(file.buffer),
             stillThere = stillAt(*tab)](editor::LanguageServers::References found) {
                nameQuestion = 0;
                const editor::Tab* now = stillThere();
                if (!now)
                {
                    return;
                }
                editor::FileSession::File& asked = now->view()->file;
                editor::TextRange name = asked.buffer.nameRangeAt(offset);
                editor::ReferenceList::Content content =
                    referencesContent(asked.buffer.text().text(name.start, name.end), std::move(found), isPartial);
                editor::ReferenceList::Counts counts = editor::ReferenceList::count(content);
                if (counts.inside == 0)
                {
                    session.showMessage(counts.outside == 0
                                            ? "No references were found"
                                            : std::format("No references in the folder, {} outside it", counts.outside));
                    return;
                }
                referencesOf = {asked.number, asked.places.mark(offset), content.name};
                showReferences(std::move(content));
            });
        if (nameQuestion == 0)
        {
            session.showMessage("No references were found");
        }
    };
    // Once the server knows all files: for a list that was made before.
    askReferencesAgain = [&] {
        editor::FileSession::File* file = session.find(referencesOf.file);
        if (!references.isPartial() || (file && servers.isIndexing(file->buffer)))
        {
            return;
        }
        servers.cancel(std::exchange(againQuestion, 0));
        if (file)
        {
            againQuestion = servers.findReferences(
                file->buffer, *referencesOf.place,
                [&, number = file->number, version = file->buffer.version()](editor::LanguageServers::References found) {
                    againQuestion = 0;
                    const editor::FileSession::File* now = session.find(number);
                    if (now && now->buffer.version() != version)
                    {
                        askReferencesAgain(); // the places may be others
                        return;
                    }
                    bool isPartial = now && servers.isIndexing(now->buffer);
                    editor::ReferenceList::Content content = referencesContent(referencesOf.name, std::move(found), isPartial);
                    editor::ReferenceList::count(content).inside > 0 ? references.show(std::move(content), true, [] {})
                                                                      : references.setWhole();
                });
        }
        if (againQuestion == 0)
        {
            references.setWhole(); // nobody knows any more
        }
    };
    {
        auto view = std::make_unique<editor::ReferencesView>(
            painter, userFiles.theme(), references,
            editor::ReferencesView::Host{
                .focused =
                    [&] {
                        resultsIn = PanelKind::References;
                        if (const editor::Tab* tab = workspace.findPanel(PanelKind::References))
                        {
                            workspace.activate(tab->number);
                        }
                    },
                .leave = [&] { workspace.focusFiles(); },
                .openSelected =
                    [&] {
                        editor::ReferenceList::Target target = references.target(references.row(references.selected()));
                        goTo(target.file, editor::FileSession::OpenAs::AsItIs, [target](editor::TextState& state) {
                            // The place, if it's still what it was.
                            const buffer::Rope& text = state.buffer().text();
                            bool isThere = target.range.end <= text.size() &&
                                           text.text(target.range.start, target.range.end).starts_with(target.text);
                            state.setCursor(isThere ? target.range.start
                                                    : text.lineStart(std::min(target.line, text.lineCount() - 1)),
                                            false);
                        });
                    },
            });
        referencesView = view.get();
        panels.add(PanelKind::References, std::move(view));
    }

    // --- Renaming ---
    editor::Rename rename(
        {
            .ask =
                [&](const std::string& question) {
                    std::array<std::string, 2> buttons = {"Rename", "Cancel"};
                    return platform::showMessageBox(focusedWindow().window(), "Rename", question, buttons, 0, 1) == 0;
                },
            .usuallyInComments = [&] { return userFiles.settings().renameInComments; },
            .changed = changed,
            .done = searchAgain,
            .notify = notify,
            .withdraw = withdraw,
            .showPlaces = showReferences,
            .renames =
                [&](const std::string& from, const std::string& to,
                    const std::vector<editor::ReferenceList::Places>& at) { references.rename(from, to, at); },
            .undoes = [&] { references.undoRename(); },
            .changedOnDisk = changedOnDisk,
        },
        {
            .runInBackground = runInBackground,
            .userIgnoreFile = platform::gitIgnoreFile(),
            .workers = std::max<size_t>(pool.threadCount(), 2) - 1,
        },
        session, servers, userFiles.languages());
    renameIn = [&](const std::filesystem::path& folder) { rename.setFolder(folder); };
    updateRename = [&] { rename.update(); };
    cancelRename = [&] { rename.cancel(); };
    auto startRename = [&] {
        const editor::Tab* tab = workspace.activeTab();
        if (tab && tab->view())
        {
            rename.start(tab->view()->file.number, [&, number = tab->number]() -> editor::TextState* {
                editor::Tab* now = workspace.activeTab(); // elsewhere it can't be typed
                return now && now->number == number && now->view() ? &now->view()->state : nullptr;
            });
        }
    };
    auto nextResult = [&](bool forward) {
        return [&, forward](AppWindow&) {
            resultsIn == PanelKind::References ? referencesView->openNext(forward)
                                               : void(searchView->runCommand(forward ? "search.next" : "search.previous"));
        };
    };
    auto goBack = [&](bool forward) {
        return [&, forward](AppWindow&) {
            std::optional<editor::PlaceHistory::Place> place = places.go(forward);
            if (!place)
            {
                return;
            }
            if (workspace.findPane(place->pane))
            {
                workspace.focusPane(place->pane);
            }
            const editor::FileSession::File* file = session.find(place->file);
            goTo(file ? file->buffer.path() : place->path, // it may have another name now
                 place->readOnly ? editor::FileSession::OpenAs::ReadOnly : editor::FileSession::OpenAs::AsItIs,
                 [mark = place->offset](editor::TextState& state) {
                     state.setCursor(std::min(*mark, state.buffer().text().size()), false);
                 });
        };
    };
    auto nextProblem = [&](bool forward) {
        return [&, forward](AppWindow&) {
            problemList.update();
            std::optional<editor::ProblemList::Place> from;
            if (const editor::Tab* tab = workspace.fileTab())
            {
                from = {tab->view()->file.number, tab->view()->state.primaryCursor().head};
            }
            std::optional<editor::ProblemList::Place> next = problemList.next(from, forward);
            next ? goToProblem(*next) : session.showMessage("There are no errors or warnings");
        };
    };
    {
        auto view = std::make_unique<editor::ProblemsView>(
            painter, userFiles.theme(), problemList,
            editor::ProblemsView::Host{
                .focused =
                    [&] {
                        if (const editor::Tab* tab = workspace.findPanel(PanelKind::Problems))
                        {
                            workspace.activate(tab->number);
                        }
                    },
                .leave = [&] { workspace.focusFiles(); },
                .openSelected =
                    [&] {
                        editor::ProblemList::Row row = problemList.row(problemList.selected());
                        goToProblem({row.file->number, row.problem->range.start});
                    },
                .folder = [&] { return project.tree() ? project.tree()->folder() : std::filesystem::path(); },
            });
        problemsView = view.get();
        panels.add(PanelKind::Problems, std::move(view));
    }

    // --- Dialogs ---
    // Ctrl+O while a dialog is up would open a second one.
    bool dialogShown = false;
    auto openDialog = [&](AppWindow& from) {
        if (dialogShown)
        {
            return;
        }
        dialogShown = true;
        platform::showOpenFileDialog(from.window(), [&](std::optional<std::filesystem::path> path) {
            dialogShown = false;
            if (path)
            {
                session.open(*path);
            }
        });
    };
    auto folderDialog = [&](AppWindow& from) {
        if (dialogShown)
        {
            return;
        }
        dialogShown = true;
        platform::showOpenFolderDialog(from.window(), [&](std::optional<std::filesystem::path> path) {
            dialogShown = false;
            if (path)
            {
                openFolder(*path);
            }
        });
    };
    auto pluginFolderDialog = [&] {
        if (dialogShown)
        {
            return;
        }
        dialogShown = true;
        platform::showOpenFolderDialog(focusedWindow().window(), [&](std::optional<std::filesystem::path> path) {
            dialogShown = false;
            if (path)
            {
                plugins.addFolder(cleanPath(*path));
            }
        });
    };
    // It's just an empty folder for now.
    auto newProject = [&](AppWindow& from) {
        if (dialogShown)
        {
            return;
        }
        dialogShown = true;
        std::vector<std::filesystem::path> recent = store.recentFolders();
        std::filesystem::path beside = !recent.empty() ? recent.front().parent_path() / "new-project"
                                                       : cleanPath("new-project");
        platform::showSaveFileDialog(from.window(), beside, [&](std::optional<std::filesystem::path> path) {
            dialogShown = false;
            if (!path)
            {
                return;
            }
            // The dialog may have asked whether to replace it: an empty folder will do.
            std::error_code ignored;
            Result<void> created = std::filesystem::is_directory(*path, ignored) &&
                                           std::filesystem::is_empty(*path, ignored)
                                       ? Result<void>()
                                       : createFolder(*path);
            if (created)
            {
                openFolder(*path);
            }
            else
            {
                session.showMessage(sentence(created.error().message), true);
            }
        });
    };
    auto saveAsDialog = [&](AppWindow& from) {
        const editor::Tab* tab = workspace.fileTab();
        if (dialogShown || !tab)
        {
            return;
        }
        dialogShown = true;
        platform::showSaveFileDialog(
            from.window(), tab->view()->file.buffer.path(),
            [&, number = tab->view()->file.number](std::optional<std::filesystem::path> path) {
                dialogShown = false;
                if (path)
                {
                    session.saveAs(number, *path);
                }
            });
    };

    // --- The user's own files ---
    auto applySettings = [&] {
        readButtons(); // the theme may be the desktop's now, or not any more
        session.setTabWidth(userFiles.settings().tabWidth);
        session.setInsertSpaces(userFiles.settings().insertSpaces);
        applyServerSettings();
        plugins.setValues(userFiles.pluginValues());
        painter.sizesChanged();
        textPainter.sizesChanged();
        bool isNew = false;
        std::vector<std::string> problems = loadFonts(isNew);
        if (isNew)
        {
            painter.setTypeface(fonts.interfaceFace());
            textPainter.setTypeface(fonts.textFace());
        }
        for (const std::unique_ptr<AppWindow>& window : windows)
        {
            window->applySettings();
        }
        if (!problems.empty())
        {
            reportProblems(problems);
        }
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
    reportProblems = report;
    settingsChanged = applySettings;
    reloadUserFile = [&](const std::filesystem::path& saved) {
        switch (userFiles.kindOf(saved))
        {
        case editor::UserFiles::Kind::None:
            break;
        case editor::UserFiles::Kind::Keys:
            report(userFiles.loadKeys());
            break;
        case editor::UserFiles::Kind::Languages:
            report(userFiles.loadLanguages());
            servers.update(); // which may be others
            refreshShown();
            break;
        case editor::UserFiles::Kind::Settings:
        {
            std::vector<std::string> problems = userFiles.loadSettings();
            minimap.reset();
            applySettings();
            report(problems);
            break;
        }
        }
    };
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

    // --- The Plugins panel ---
    // An installed one's folder goes to the trash.
    auto deletePlugin = [&](const editor::PluginInfo& plugin) {
        std::string title = std::format("Move to {}", project::trashTitle);
        std::array<std::string, 2> buttons = {title, "Cancel"};
        if (platform::showMessageBox(focusedWindow().window(), "Remove",
                                     std::format("Move the plugin \"{}\" to the {}?", plugin.name, project::trashTitle),
                                     buttons, 0, 1) != 0)
        {
            return;
        }
        plugins.prepareRemoval(plugin.folder);
        auto finished = [&, id = plugin.id](const Result<void>& done) {
            done ? plugins.removed(id) : session.showMessage(sentence(done.error().message), true);
        };
        runInBackground([&, finished, folder = plugin.folder]() -> std::function<void()> {
            Result<bool> moved = project::moveToTrash(folder);
            return [&, finished, folder, moved] {
                if (!moved || *moved)
                {
                    finished(moved ? Result<void>() : std::unexpected(moved.error()));
                }
                else if (askDelete(folder))
                {
                    runInBackground([finished, folder]() -> std::function<void()> {
                        Result<void> done = deletePath(folder);
                        return [finished, done] { finished(done); };
                    });
                }
            };
        });
    };
    {
        auto view = std::make_unique<editor::PluginsView>(
            painter, userFiles.theme(),
            editor::PluginsView::Host{
                .focused =
                    [&] {
                        if (const editor::Tab* tab = workspace.findPanel(PanelKind::Plugins))
                        {
                            workspace.activate(tab->number);
                        }
                    },
                .leave = [&] { workspace.focusFiles(); },
                .list = [&] { return plugins.list(); },
                .lostKeys =
                    [&](const editor::PluginInfo& plugin) {
                        std::vector<std::string> texts;
                        for (const editor::UserFiles::LostKeys& lost : userFiles.lostKeys())
                        {
                            if (lost.command.starts_with(plugin.id + "."))
                            {
                                std::string taken = std::format("{} is taken by {}", ui::keysText(lost.keys),
                                                                plugins.titleOf(lost.takenBy));
                                texts.push_back(lost.hasOther
                                                    ? taken + "."
                                                    : std::format("{}, so \"{}\" has no key.", taken,
                                                                  plugins.shortTitleOf(lost.command)));
                            }
                        }
                        return texts;
                    },
                .folderText = platform::pathForPeople,
                .whenEmpty = std::format("No plugins. They go in {}.",
                                         platform::pathForPeople(inside(platform::dataFolder(), "plugins"))),
                .run = [&](std::string_view) { pluginFolderDialog(); },
                .runFor =
                    [&](const editor::PluginInfo& plugin, std::string_view command) {
                        if (command == "plugins.turnOnOff")
                        {
                            plugin.mayTurnOff ? plugins.turnOff(plugin.id) : plugins.turnOn(plugin.id);
                        }
                        else if (command == "plugins.reload")
                        {
                            plugins.reload(plugin.id);
                        }
                        else if (command == "plugins.restart")
                        {
                            plugins.restart();
                        }
                        else if (command == "plugins.settings")
                        {
                            edit(userFiles.settingsFile());
                        }
                        else if (command == "plugins.remove")
                        {
                            plugin.inDevelopment ? plugins.forget(plugin.id) : deletePlugin(plugin);
                        }
                        else if (Result<void> opened = platform::openPage(lsp::uriOf(plugin.folder)); !opened)
                        {
                            session.showMessage(sentence(opened.error().message), true);
                        }
                    },
            });
        pluginsView = view.get();
        panels.add(PanelKind::Plugins, std::move(view));
    }

    // --- Zoom ---
    auto saveZoom = [&] {
        if (std::exchange(zoomDue, std::nullopt))
        {
            store.saveZoom(zoom);
        }
    };
    auto zoomBy = [&](std::string_view command) {
        return [&, command](AppWindow&) {
            editor::Zoom before = std::exchange(zoom, *editor::zoomAfter(command, zoom));
            if (zoom != before)
            {
                applySettings();
                zoomDue = Clock::now() + zoomDelay;
            }
            bool isText = command.starts_with("zoom.text");
            session.showMessage(std::format("{}: {}%", isText ? "Text zoom" : "Zoom", isText ? zoom.text : zoom.everything));
        };
    };

    // --- The commands no widget or window carries out ---
    auto quit = [&] {
        if (folderReplace.isRunning())
        {
            session.showMessage("Still replacing in files. Try again when it's done", true);
            return;
        }
        if (rename.isRunning())
        {
            session.showMessage("Still renaming. Try again when it's done", true);
            return;
        }
        rename.cancel();
        session.whenAllHandled([&] {
            saveSession(true);
            saveZoom();
            backup.discardAtEnd();
            running = false;
        });
    };
    struct AppCommand
    {
        std::string_view name;
        std::function<void(AppWindow& from)> run;
    };
    // Commands of the file tree, given while something else has the focus.
    auto inFileTree = [&](std::string_view name) {
        return [&, name](AppWindow&) {
            if (!project.tree())
            {
                session.showMessage("Open a folder first: Ctrl+K Ctrl+O", true);
                return;
            }
            workspace.focusPanel(PanelKind::Files);
            if (name == "files.delete")
            {
                // Not at once: what's selected may not have been in sight.
                session.showMessage("Select what to delete, and press Delete");
                return;
            }
            fileTree->runCommand(name);
        };
    };
    // Those of the Search panel, given while something else has the focus.
    auto inSearch = [&](std::string_view name) {
        return [&, name](AppWindow&) {
            if (!project.tree())
            {
                session.showMessage("Open a folder first: Ctrl+K Ctrl+O", true);
                return;
            }
            bool isShow = name == "search.show" || name == "search.showReplace";
            if (!isShow)
            {
                workspace.focusPanel(PanelKind::Search);
                searchView->runCommand(name);
                return;
            }
            // What's selected in a line is what to look for.
            std::optional<std::string> text;
            if (const editor::Tab* tab = workspace.activeTab(); tab && tab->view())
            {
                const editor::TextState& state = tab->view()->state;
                const editor::Cursor& cursor = state.primaryCursor();
                const buffer::Rope& rope = state.buffer().text();
                if (cursor.hasSelection() && rope.lineOf(cursor.start()) == rope.lineOf(cursor.end()))
                {
                    text = rope.text(cursor.start(), cursor.end());
                }
            }
            workspace.focusPanel(PanelKind::Search);
            searchView->open(name == "search.showReplace", text);
        };
    };
    // Gives a panel the keyboard, or hides it if it has that.
    auto toggleFocused = [&](PanelKind panel) {
        return [&, panel](AppWindow&) {
            const editor::Tab* active = workspace.activeTab();
            bool isIn = active && active->panel() && *active->panel() == panel;
            isIn ? workspace.hidePanel(panel) : workspace.focusPanel(panel);
        };
    };
    // From elsewhere: shows the panel, with what's selected in it.
    auto inPlugins = [&](std::string_view name) {
        return [&, name](AppWindow&) {
            workspace.focusPanel(PanelKind::Plugins);
            pluginsView->runCommand(name);
        };
    };
    using editor::Side;
    const AppCommand appCommands[] = {
        {"file.open", openDialog},
        {"project.open", folderDialog},
        {"project.new", newProject},
        {"project.openRecent",
         [&](AppWindow& from) {
             std::vector<std::filesystem::path> folders = store.recentFolders();
             if (project.tree())
             {
                 std::erase(folders, project.tree()->folder());
             }
             if (folders.empty())
             {
                 session.showMessage("No other folder was open yet");
                 return;
             }
             from.openPicker(std::make_shared<editor::RecentFoldersList>(std::move(folders)), "project.openRecent",
                             [&](const std::string& choice) { openFolder(pathFromText(choice)); });
         }},
        {"file.quickOpen",
         [&](AppWindow& from) {
             from.openPicker(quickOpen.open(currentFile()), "file.quickOpen",
                             [&](const std::string& choice) { session.open(quickOpen.fileOf(choice)); });
         }},
        {"zoom.in", zoomBy("zoom.in")},
        {"zoom.out", zoomBy("zoom.out")},
        {"zoom.textIn", zoomBy("zoom.textIn")},
        {"zoom.textOut", zoomBy("zoom.textOut")},
        {"zoom.reset", zoomBy("zoom.reset")},
        {"files.toggle", [&](AppWindow&) { workspace.togglePanel(PanelKind::Files); }},
        {"minimap.toggle",
         [&](AppWindow&) {
             minimap = !minimap.value_or(userFiles.settings().minimap);
             for (const std::unique_ptr<AppWindow>& window : windows)
             {
                 window->applySettings();
             }
         }},
        {"code.undoRename", [&](AppWindow&) { rename.undo(); }},
        {"go.definition", [&](AppWindow&) { goToDefinition(); }},
        {"go.references", [&](AppWindow&) { goToReferences(); }},
        {"go.implementations", [&](AppWindow&) { goToDefinitions(DefinitionsOf::Implementations); }},
        {"go.back", goBack(false)},
        {"go.forward", goBack(true)},
        {"files.focus", [&](AppWindow&) { workspace.focusPanel(PanelKind::Files); }},
        {"problems.toggle", toggleFocused(PanelKind::Problems)},
        {"references.toggle", toggleFocused(PanelKind::References)},
        {"problems.next", nextProblem(true)},
        {"problems.previous", nextProblem(false)},
        {"servers.restart", [&](AppWindow&) { servers.restart(); }},
        {"plugins.restart", [&](AppWindow&) { plugins.restart(); }},
        {"plugins.toggle", toggleFocused(PanelKind::Plugins)},
        {"plugins.addFolder", inPlugins("plugins.addFolder")},
        {"plugins.turnOnOff", inPlugins("plugins.turnOnOff")},
        {"plugins.reload", inPlugins("plugins.reload")},
        {"plugins.openFolder", inPlugins("plugins.openFolder")},
        {"plugins.settings", inPlugins("plugins.settings")},
        {"plugins.remove", inPlugins("plugins.remove")},
        {"files.newFile", inFileTree("files.newFile")},
        {"files.newFolder", inFileTree("files.newFolder")},
        {"files.rename", inFileTree("files.rename")},
        {"files.delete", inFileTree("files.delete")},
        {"search.show", inSearch("search.show")},
        {"search.showReplace", inSearch("search.showReplace")},
        {"search.toggle", [&](AppWindow&) { workspace.togglePanel(PanelKind::Search); }},
        {"search.next", nextResult(true)},
        {"search.previous", nextResult(false)},
        {"search.undoReplace",
         [&](AppWindow&) {
             folderReplace.canUndo() ? folderReplace.undo()
                                     : session.showMessage("There's no replacement in files to undo");
         }},
        {"search.run", inSearch("search.run")},
        {"search.matchCase", inSearch("search.matchCase")},
        {"search.wholeWords", inSearch("search.wholeWords")},
        {"search.regex", inSearch("search.regex")},
        {"search.toggleReplace", inSearch("search.toggleReplace")},
        {"search.replaceAll", inSearch("search.replaceAll")},
        {"search.otherField", inSearch("search.otherField")},
        {"search.toResults", inSearch("search.toResults")},
        {"file.save",
         [&](AppWindow&) {
             if (const editor::Tab* tab = workspace.fileTab())
             {
                 session.save(tab->view()->file.number);
             }
         }},
        {"file.saveAs", saveAsDialog},
        {"file.encoding",
         [&](AppWindow& from) {
             const editor::Tab* tab = workspace.fileTab();
             if (!tab)
             {
                 session.showMessage("There's no file open to change the encoding of");
                 return;
             }
             const editor::FileSession::File& file = tab->view()->file;
             from.openPicker(std::make_shared<editor::EncodingList>(file.buffer.encoding()), "file.encoding",
                             [&, number = file.number](const std::string& choice) {
                                 session.changeEncoding(number, *buffer::encodingNamed(choice));
                             });
         }},
        {"file.indentation",
         [&](AppWindow& from) {
             const editor::Tab* tab = workspace.fileTab();
             if (!tab)
             {
                 session.showMessage("There's no file open to change the indentation of");
                 return;
             }
             const editor::FileSession::File& file = tab->view()->file;
             from.openPicker(std::make_shared<editor::IndentationList>(file.buffer.indentation()), "file.indentation",
                             [&, number = file.number](const std::string& choice) {
                                 if (editor::FileSession::File* chosen = session.find(number))
                                 {
                                     chosen->buffer.setIndentation(*editor::indentationNamed(choice));
                                     refreshShown();
                                 }
                             });
         }},
        {"file.close", [&](AppWindow&) { workspace.closeTab(workspace.focusedPane().active); }},
        {"file.nextRecent", [&](AppWindow&) { workspace.switchRecent(true); }},
        {"file.previousRecent", [&](AppWindow&) { workspace.switchRecent(false); }},
        {"pane.splitRight", [&](AppWindow&) { workspace.split(Side::Right); }},
        {"pane.splitDown", [&](AppWindow&) { workspace.split(Side::Down); }},
        {"pane.focusLeft", [&](AppWindow&) { workspace.focusSide(Side::Left); }},
        {"pane.focusRight", [&](AppWindow&) { workspace.focusSide(Side::Right); }},
        {"pane.focusUp", [&](AppWindow&) { workspace.focusSide(Side::Up); }},
        {"pane.focusDown", [&](AppWindow&) { workspace.focusSide(Side::Down); }},
        {"tab.moveLeft", [&](AppWindow&) { workspace.moveTab(Side::Left); }},
        {"tab.moveRight", [&](AppWindow&) { workspace.moveTab(Side::Right); }},
        {"tab.moveUp", [&](AppWindow&) { workspace.moveTab(Side::Up); }},
        {"tab.moveDown", [&](AppWindow&) { workspace.moveTab(Side::Down); }},
        {"tab.toNewWindow", [&](AppWindow&) { workspace.moveTabToNewWindow(workspace.focusedPane().active); }},
        {"tab.toNextWindow", [&](AppWindow&) { workspace.moveTabToNextWindow(); }},
        {"keys.edit", [&](AppWindow&) { edit(userFiles.keysFile()); }},
        {"settings.edit", [&](AppWindow&) { edit(userFiles.settingsFile()); }},
        {"project.settings",
         [&](AppWindow&) {
             if (!project.tree())
             {
                 session.showMessage("Open a folder first: Ctrl+K Ctrl+O", true);
                 return;
             }
             edit(userFiles.projectSettingsFile());
         }},
        {"theme.edit", [&](AppWindow&) { edit(userFiles.themeFile()); }},
        {"language.edit",
         [&](AppWindow&) {
             std::filesystem::path file = currentFile();
             file.empty() ? session.showMessage("Open a file in the language first", true)
                          : edit(userFiles.languageFile(file));
         }},
        {"window.close",
         [&](AppWindow& from) { from.isMain() ? quit() : workspace.closeWindow(from.number()); }},
    };

    tellSaved = [&](const std::filesystem::path& path) { servers.saved(path); };
    applyServerSettings();

    // --- The windows ---
    app::CarriedTab carriedTab(workspace, [&](uint64_t number) {
        auto found = std::ranges::find(windows, number, &AppWindow::number);
        return found != windows.end() && !(*found)->isClosed() ? found->get() : nullptr;
    });
    AppWindow::Shared shared = {
        .renderer = **renderer,
        .painter = painter,
        .textPainter = textPainter,
        .userFiles = userFiles,
        .workspace = workspace,
        .panels = panels,
        .finding = {findSettings, runInBackground},
        .buttonImages = buttonImages,
        .buttons = desktopButtons(),
        .zoom = zoom,
        .minimap = minimap,
        .notices = notices,
        .problems = problemList,
        .servers = servers,
        .plugins = plugins,
        .goToDefinition = goToDefinition,
        .rename = rename,
        .startRename = startRename,
        .closeNotice =
            [&](uint64_t notice) {
                notices.close(notice);
                refreshShown();
            },
        .tornOff = {},
        .recentCommands = {},
        .dragLeaves = {},
        .showsStart = showsStart,
        .recentFolders = [&] { return store.recentFolders(); },
        .openFolder = openFolder,
        .runCommand =
            [&](AppWindow& from, std::string_view name) {
                auto command = std::ranges::find(appCommands, name, &AppCommand::name);
                if (command != std::end(appCommands))
                {
                    command->run(from);
                }
                else
                {
                    plugins.run(name);
                }
            },
        .changed = changed,
    };
    // Something in KDE's configuration folder changed. Programs write their
    // settings there all the time, so mostly it's nothing to do with this.
    desktopChanged = [&] {
        bool newColors = readColors();
        if (newColors)
        {
            report(userFiles.setDesktopTheme(editor::readColorScheme(colorScheme)));
        }
        editor::ButtonLayout buttons = desktopButtons();
        bool newButtons = readButtons();
        if (newColors || newButtons || buttons != shared.buttons)
        {
            shared.buttons = std::move(buttons);
            applySettings();
        }
    };
    watchFolders();
    if (platform::canDragWindows())
    {
        shared.dragLeaves = [&](AppWindow& from, std::unique_ptr<ui::Drag> drag) {
            shared.tornOff = carriedTab.takeFrom(from, std::move(drag));
        };
    }

    // What to start with: files, a folder, or what was open last.
    std::vector<std::filesystem::path> filesToOpen;
    std::filesystem::path folderToOpen;
    for (const std::filesystem::path& path : toOpen)
    {
        std::error_code unknown; // then it's tried as a file, which says what's wrong
        bool isFolder = std::filesystem::is_directory(path, unknown);
        isFolder ? void(folderToOpen = cleanPath(path)) : filesToOpen.push_back(cleanPath(path));
    }
    auto isFree = [&](const std::filesystem::path& folder) {
        Result<std::optional<FileLock>> lock = store.lock(folder);
        return !lock || lock->has_value();
    };
    if (toOpen.empty() && userFiles.settings().reopenLast)
    {
        std::vector<std::filesystem::path> recent = store.recentFolders();
        std::error_code ignored;
        if (!recent.empty() && std::filesystem::is_directory(recent.front(), ignored) && isFree(recent.front()))
        {
            folderToOpen = recent.front();
        }
    }
    bool isTaken = !folderToOpen.empty() && !isFree(folderToOpen);
    bool mayAsk = isTaken;
    std::string otherFolder; // a folder with unsaved text that isn't being opened
    for (const editor::UnsavedBackup::Leftover& leftover : editor::UnsavedBackup::findLeftovers(unsavedFolder))
    {
        bool isOurs = leftover.project.empty() || leftover.project == folderToOpen;
        mayAsk |= isOurs;
        otherFolder = isOurs ? otherFolder : pathText(leftover.project.filename());
    }
    if (std::optional<editor::SavedSession> saved =
            folderToOpen.empty() || isTaken ? std::nullopt : store.load(folderToOpen))
    {
        workspace.setWindowSize(workspace.mainWindow(), saved->windows.front().size);
    }
    // A message box needs a window that's there to be seen.
    std::function<void()> startLater;
    auto start = [&] {
        restore(std::nullopt, {});
        if (!folderToOpen.empty())
        {
            openFolder(folderToOpen);
        }
        starting = false;
        for (const std::filesystem::path& file : filesToOpen)
        {
            session.open(file);
        }
        if (!otherFolder.empty())
        {
            session.showMessage(std::format("There are unsaved changes in {}: open it to restore them",
                                            otherFolder));
        }
        plugins.load();
        report(startProblems);
        refreshWindows();
    };
    Result<std::unique_ptr<AppWindow>> mainWindow = AppWindow::create(shared, workspace.mainWindow());
    if (!mainWindow)
    {
        logError("{}", mainWindow.error().message);
        return EXIT_FAILURE;
    }
    windows.push_back(std::move(*mainWindow));
    mayAsk ? void(startLater = start) : start();

    // Makes the windows that are new in the workspace.
    auto makeWindows = [&] {
        std::vector<uint64_t> missing;
        for (const std::unique_ptr<editor::DocumentArea>& area : workspace.windows())
        {
            if (!std::ranges::contains(windows, area->number, &AppWindow::number))
            {
                missing.push_back(area->number);
            }
        }
        for (uint64_t number : missing)
        {
            Result<std::unique_ptr<AppWindow>> window = AppWindow::create(shared, number);
            if (window)
            {
                windows.push_back(std::move(*window));
                continue;
            }
            logError("{}", window.error().message);
            workspace.mergeIntoMain(number);
            session.showMessage(sentence(window.error().message), true);
        }
    };
    // Destroys those that are gone from it.
    auto destroyWindows = [&] {
        std::erase_if(windows, [](const auto& window) { return window->isClosed(); });
    };
    // When a command moves the focus to another window, the system has to
    // follow. Not while the user is in another program.
    uint64_t focusShown = workspace.mainWindow();
    auto followFocus = [&] {
        if (carriedTab.isActive())
        {
            return; // once it's dropped
        }
        uint64_t before = std::exchange(focusShown, workspace.focusedWindow());
        if (focusShown != before && !focusedWindow().hasSystemFocus() &&
            std::ranges::any_of(windows, &AppWindow::hasSystemFocus))
        {
            focusedWindow().raise();
        }
    };

    // A click anywhere else uses the name that's being typed in the file tree.
    // Before the event does anything, as another tab would end the naming.
    // Clicks in the tree are its own to handle.
    auto leaveNaming = [&](const platform::Event& event, const AppWindow& window) {
        using platform::EventType;
        bool elsewhere = &window != &focusedWindow(); // the tree is in the focused one, while a name is typed
        if ((event.type == EventType::FocusGained && elsewhere) ||
            (event.type == EventType::MouseDown &&
             (elsewhere || !fileTree->bounds().contains(event.x, event.y))))
        {
            fileTree->leaveNaming();
        }
    };

    auto handleEvent = [&](const platform::Event& event) {
        using platform::EventType;
        switch (event.type)
        {
        case EventType::Quit:
            quit();
            break;
        case EventType::TasksPosted:
            platform::runPostedTasks();
            break;
        case EventType::SystemThemeChanged:
        {
            std::vector<std::string> problems = userFiles.setSystemDark(platform::systemPrefersDark());
            applySettings();
            report(problems);
            break;
        }
        default:
        {
            // Not found if the window was destroyed meanwhile.
            auto found = std::ranges::find_if(
                windows, [&](const auto& window) { return window->window().id() == event.window; });
            AppWindow* window = found != windows.end() ? found->get() : nullptr;
            if (event.type == EventType::DragMoved || event.type == EventType::DragDropped ||
                event.type == EventType::DragCancelled)
            {
                carriedTab.handleEvent(event, window);
            }
            // No shortcuts during a drag: they could close what's dragged.
            else if (window && !(carriedTab.isActive() &&
                                 (event.type == EventType::KeyDown || event.type == EventType::TextInput)))
            {
                leaveNaming(event, *window);
                window->handleEvent(event);
            }
            break;
        }
        }
    };

    while (true)
    {
        // Everything that's waiting comes first, so a burst of events (e.g. a
        // resize drag) costs one frame, and a frame shows the newest input.
        while (std::optional<platform::Event> event = platform::pollEvent())
        {
            handleEvent(*event);
        }
        if (!running)
        {
            return EXIT_SUCCESS;
        }
        if (startLater && windows.front()->hasDrawn())
        {
            std::exchange(startLater, {})();
        }
        makeWindows();
        carriedTab.begin();
        // What waits for a pause in typing: a search, copies of unsaved text,
        // and the session.
        Clock::time_point now = Clock::now();
        if (std::optional<Clock::time_point> due = folderSearch.startsAt(); due && *due <= now)
        {
            folderSearch.startDue();
        }
        if (std::optional<Clock::time_point> due = backup.dueAt(); due && *due <= now)
        {
            backup.writeDue(session.files(), now);
        }
        if (sessionDue && *sessionDue <= now)
        {
            saveSession(false);
        }
        if (std::optional<Clock::time_point> due = servers.dueAt(); due && *due <= now)
        {
            servers.runDue();
        }
        if (std::optional<Clock::time_point> due = plugins.dueAt(); due && *due <= now)
        {
            plugins.runDue();
        }
        if (std::optional<Clock::time_point> due = notices.dueAt(); due && *due <= now)
        {
            notices.removeOld(now);
            refreshShown();
        }
        if (zoomDue && *zoomDue <= now)
        {
            saveZoom();
        }
        std::optional<Clock::time_point> workDue;
        for (std::optional<Clock::time_point> due : {folderSearch.startsAt(), backup.dueAt(), sessionDue, zoomDue, servers.dueAt(),
                                                       plugins.dueAt(), notices.dueAt()})
        {
            workDue = due && (!workDue || *due < *workDue) ? due : workDue;
        }
        // Before any goes: the one with the keyboard may be among them, and
        // then the system would pick the next itself.
        followFocus();
        destroyWindows();

        // Then the window whose step is to be over first, once it's due. Each
        // has its own times, so one on a slow display doesn't hold up the
        // others.
        AppWindow* next = nullptr;
        AppWindow::Step first;
        for (const std::unique_ptr<AppWindow>& window : windows)
        {
            std::optional<AppWindow::Step> step = window->nextStep();
            if (step && (!next || step->over < first.over))
            {
                next = window.get();
                first = *step;
            }
        }
        if (!next && !workDue)
        {
            handleEvent(platform::waitEvent());
            continue;
        }
        if (workDue && (!next || *workDue < first.due))
        {
            auto left = std::chrono::ceil<std::chrono::milliseconds>(*workDue - Clock::now());
            if (std::optional<platform::Event> event = platform::waitEventFor(std::max(left, exactSleep)))
            {
                handleEvent(*event);
            }
            continue;
        }
        auto left = std::chrono::floor<std::chrono::milliseconds>(first.due - AppWindow::Clock::now());
        if (left > exactSleep)
        {
            if (std::optional<platform::Event> event = platform::waitEventFor(left - exactSleep))
            {
                handleEvent(*event);
            }
        }
        else if (first.due > AppWindow::Clock::now())
        {
            platform::sleepUntil(first.due);
        }
        else if (Result<void> stepped = next->step(); !stepped)
        {
            logError("{}", stepped.error().message);
            return EXIT_FAILURE;
        }
    }
}

} // namespace

int main(int argc, char** argv)
{
    // --linear: blend in linear light instead of sRGB space (spec §10.3).
    osmium::render::BlendSpace blendSpace = osmium::render::BlendSpace::Srgb;
    // Everything else is a file or a folder to open.
    std::vector<std::filesystem::path> toOpen;
    for (const std::filesystem::path& argument : osmium::platform::commandLine(argc, argv))
    {
        if (argument == "--linear")
        {
            blendSpace = osmium::render::BlendSpace::Linear;
        }
        else
        {
            toOpen.push_back(argument);
        }
    }

    if (osmium::Result<void> started = osmium::platform::initialize(); !started)
    {
        osmium::logError("{}", started.error().message);
        return EXIT_FAILURE;
    }
    // run() owns the windows, the renderer and the worker pool, so all are
    // gone before the platform layer shuts down.
    int exitCode = run(blendSpace, toOpen);
    osmium::platform::shutdown();
    return exitCode;
}
