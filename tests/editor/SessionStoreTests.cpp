// What's remembered of a folder: written, read again, and put back.

#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "WorkspaceFixture.h"
#include "core/Json.h"
#include "editor/SessionStore.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

using namespace osmium;
using namespace osmium::editor;
using osmium::editor::testing::Fixture;

namespace {

// The windows' panes, from left to right and top to bottom, by their files,
// the active one in capitals: "aB c | a". A panel is a "#".
std::string show(const Workspace& workspace)
{
    std::string out;
    for (const auto& window : workspace.windows())
    {
        out += &window != &workspace.windows().front() ? " |" : "";
        for (uint64_t number : window->layout.panes())
        {
            const Pane& pane = *workspace.findPane(number);
            std::string tabs = Fixture::tabsOf(pane);
            for (size_t i = 0; i < pane.tabs.size(); ++i)
            {
                bool active = pane.tabs[i]->number == pane.active && tabs[i] >= 'a';
                tabs[i] = active ? static_cast<char>(tabs[i] - 'a' + 'A') : tabs[i];
            }
            out += (out.empty() ? "" : " ") + tabs;
        }
    }
    return out;
}

// Through the file's format, as it would be.
SavedSession reread(const SavedSession& session)
{
    Result<Json> json = Json::parse(toJson(session).write());
    REQUIRE(json);
    return readSession(*json);
}

SavedTab fileTab(const std::filesystem::path& path)
{
    SavedTab tab;
    tab.file = path;
    return tab;
}

} // namespace

TEST_CASE("session: panes, tabs, windows and cursors come back")
{
    SavedSession saved;
    std::string shown;
    {
        Fixture f;
        std::ofstream(f.file("a"), std::ios::binary) << "one\n\ttwo\nthree";
        f.load("ab");
        f.workspace.split(Side::Right);
        f.load("c");
        f.workspace.split(Side::Down);
        f.workspace.showPanel(PanelKind::Files);
        f.load("a");
        TextState& state = f.workspace.activeTab()->view()->state;
        state.setSelection(1, 6);
        state.scroll.line = 1.5;
        shown = show(f.workspace);
        saved = reread(f.workspace.saved());
        CHECK(toJson(saved).write() == toJson(f.workspace.saved()).write());
    }
    Fixture f;
    std::ofstream(f.file("a"), std::ios::binary) << "one\n\ttwo\nthree";
    bool done = false;
    f.workspace.restore(saved, {}, [&] { done = true; });
    CHECK(!done);
    f.runAll();
    CHECK(done);
    CHECK(show(f.workspace) == shown);
    REQUIRE(f.workspace.activeTab());
    REQUIRE(f.workspace.activeTab()->view());
    const TextState& state = f.workspace.activeTab()->view()->state;
    CHECK(state.primaryCursor().anchor == 1);
    CHECK(state.primaryCursor().head == 6);
    CHECK(state.scroll.line == 1.5);
    CHECK(f.asked == 0);
    // And from there on it's a workspace like any other.
    f.workspace.split(Side::Left);
    f.type("x");
    CHECK(f.buffer().modified());
}

TEST_CASE("session: read-only files stay that")
{
    SavedSession saved;
    {
        Fixture f;
        f.load("a");
        f.session.open(f.file("b"), {}, FileSession::OpenAs::ReadOnly);
        f.runAll();
        saved = reread(f.workspace.saved());
    }
    Fixture f;
    f.workspace.restore(saved, {}, [] {});
    f.runAll();
    REQUIRE(f.session.files().size() == 2);
    for (const auto& file : f.session.files())
    {
        CHECK(file->buffer.isReadOnly() == (file->buffer.path().filename() == "b"));
    }
}

TEST_CASE("session: a hidden panel is shown again where it was")
{
    SavedSession saved;
    {
        Fixture f;
        f.load("a");
        f.workspace.showPanel(PanelKind::Files);
        f.workspace.focusFiles();
        f.workspace.hidePanel(PanelKind::Files);
        REQUIRE(show(f.workspace) == "A");
        saved = reread(f.workspace.saved());
    }
    Fixture f;
    f.workspace.restore(saved, {}, [] {});
    f.runAll();
    CHECK(show(f.workspace) == "A");
    f.workspace.showPanel(PanelKind::Files);
    CHECK(show(f.workspace) == "# A");
}

TEST_CASE("session: files that are gone are left out, and so are panes without any")
{
    SavedSession saved;
    {
        Fixture f;
        f.load("ab");
        f.workspace.split(Side::Right);
        f.load("c");
        f.workspace.closeTab(f.tab(0)); // b's second one
        REQUIRE(show(f.workspace) == "aB C");
        saved = f.workspace.saved();
    }
    Fixture f;
    std::filesystem::remove(f.file("c"));
    std::filesystem::remove(f.file("b"));
    f.workspace.restore(saved, {}, [] {});
    f.runAll();
    CHECK(show(f.workspace) == "A");
}

TEST_CASE("session: what's opened before it's there stays, and is in front")
{
    SavedSession saved;
    {
        Fixture f;
        f.load("ab");
        saved = f.workspace.saved();
    }
    Fixture f;
    f.workspace.restore(saved, {}, [] {});
    std::deque<FileSession::Job> restoring = std::move(f.jobs);
    f.jobs.clear();
    f.load("c");
    f.type("!");
    f.jobs = std::move(restoring);
    f.runAll();
    CHECK(show(f.workspace) == "abC");
    CHECK(f.text() == "!C");
}

TEST_CASE("session: unsaved text comes back as an edit")
{
    Fixture f;
    auto unsaved = [&](const char* name, std::string text, uint64_t hash) {
        return Workspace::Unsaved{f.file(name), [text, hash]() -> Result<FileSession::UnsavedText> {
                                      return FileSession::UnsavedText{text, hash};
                                  }};
    };
    SavedSession saved;
    {
        SavedPane pane;
        pane.number = 1;
        pane.tabs = {fileTab(f.file("a"))};
        PaneLayout::Node layout;
        layout.number = 1;
        saved.windows.push_back({.layout = layout});
        saved.panes.push_back(pane);
    }
    SUBCASE("on what's still the same on disk")
    {
        f.workspace.restore(saved, {unsaved("a", "A more", hashOf(buffer::Rope("A")))}, [] {});
        f.runAll();
        CHECK(f.text() == "A more");
        CHECK(f.buffer().modified());
        CHECK(f.session.files().front()->onDisk.text.text() == "A");
        f.workspace.activeTab()->view()->state.undo();
        CHECK(f.text() == "A");
        CHECK(!f.buffer().modified());
    }
    SUBCASE("on something else: saving asks first")
    {
        f.workspace.restore(saved, {unsaved("a", "mine", hashOf(buffer::Rope("before")))}, [] {});
        f.runAll();
        CHECK(f.text() == "mine");
        CHECK(f.buffer().modified());
        f.save();
        f.runAll();
        CHECK(f.askedOverwrite == 1);
        CHECK(f.onDisk("a") == "A");
        f.overwrite = true;
        f.save();
        f.runAll();
        CHECK(f.onDisk("a") == "mine");
    }
    SUBCASE("of a file that's gone, and one without a tab")
    {
        std::filesystem::remove(f.file("a"));
        f.workspace.restore(saved, {unsaved("a", "kept", 1), unsaved("b", "B2", hashOf(buffer::Rope("B")))}, [] {});
        f.runAll();
        CHECK(f.session.files().size() == 2);
        for (const auto& file : f.session.files())
        {
            CHECK(file->buffer.modified());
            CHECK(file->buffer.text().text() == (file->buffer.path() == f.file("a") ? "kept" : "B2"));
        }
    }
}

TEST_CASE("session: a file that makes no sense does no harm")
{
    for (const char* text : {"[]", "{}", R"({"windows": [{}], "panes": [{}]})",
                             R"({"windows": [{"layout": {"split": "row", "children": [{"pane": 1}, {"pane": 1},
                                 {"split": "row", "children": []}, {"pane": -3}, {"pane": 1e99}]}}],
                                 "panes": [{"pane": 1, "active": 7, "recent": [9, 0, 0], "tabs": [{}, {"panel": "x"}]},
                                           {"pane": 1, "tabs": [{"panel": "files"}, {"panel": "files"}]}],
                                 "recentPanes": [5, 1], "hiddenPanels": [{"panel": "search", "pane": 8}]})",
                             R"({"windows": [{"layout": {"pane": 1, "hidden": true}}]})"})
    {
        Result<Json> json = Json::parse(text);
        REQUIRE(json);
        Fixture f;
        f.workspace.restore(readSession(*json), {}, [] {});
        f.runAll();
        CHECK(f.workspace.panes().size() <= 2); // the tree, and a place for files
        f.workspace.showPanel(PanelKind::Files);
        f.load("a");
        CHECK(f.text() == "A");
    }
}

TEST_CASE("store: folders and their sessions")
{
    std::filesystem::path state = std::filesystem::temp_directory_path() / "osmium-state-test";
    std::filesystem::remove_all(state);
    std::filesystem::path one = state / "x" / "same";
    std::filesystem::path two = state / "y" / "same";
    {
        SessionStore store(state / "new");
        CHECK(store.recentFolders().empty());
        store.opened(one);
        store.opened(two);
        store.opened(one);
        CHECK(store.recentFolders() == std::vector{one, two});

        SavedSession session;
        session.windows.push_back({.layout = {.number = 3}, .size = {800, 600, true}});
        session.expandedFolders = {one / "src"};
        CHECK(!store.load(one));
        std::function<void()> older = store.save(one, SavedSession());
        store.save(one, session)();
        CHECK(!store.save(one, session)); // the same
        older(); // too late
        std::optional<SavedSession> loaded = SessionStore(state / "new").load(one);
        REQUIRE(loaded);
        CHECK(loaded->windows[0].layout.number == 3);
        CHECK(loaded->windows[0].size.width == 800);
        CHECK(loaded->windows[0].size.maximized);
        CHECK(loaded->expandedFolders == session.expandedFolders);
        CHECK(!store.load(two)); // another folder, though it has the same name

        // One Osmium at a time.
        Result<std::optional<FileLock>> lock = store.lock(one);
        REQUIRE(lock);
        CHECK(lock->has_value());
        CHECK(!store.lock(one)->has_value());
        CHECK(store.lock(two)->has_value());

        store.forget(two);
        CHECK(store.recentFolders() == std::vector{one});
        // The oldest are forgotten, except for one that's open.
        for (size_t i = 0; i < SessionStore::mostFolders; ++i)
        {
            store.opened(state / std::to_string(i));
        }
        CHECK(store.recentFolders().size() == SessionStore::mostFolders);
        CHECK(!std::ranges::contains(store.recentFolders(), one));
        CHECK(store.load(one));
    }
    SessionStore nowhere{std::filesystem::path()};
    nowhere.opened(one);
    CHECK(nowhere.recentFolders().empty());
    CHECK(!nowhere.lock(one));
    CHECK(!nowhere.save(one, {}));
    std::filesystem::remove_all(state);
}

TEST_CASE("session store: the zoom is remembered")
{
    Fixture f;
    SessionStore store(f.folder / "state");
    CHECK(store.zoom() == Zoom{});
    store.saveZoom({150, 90});
    CHECK(SessionStore(f.folder / "state").zoom() == Zoom{150, 90});
    std::ofstream(f.folder / "state" / "zoom.json") << R"({"everything": 5000, "text": "x"})";
    CHECK(store.zoom() == Zoom{}); // it makes no sense
    SessionStore nowhere("");
    nowhere.saveZoom({150, 90});
    CHECK(nowhere.zoom() == Zoom{});
}
