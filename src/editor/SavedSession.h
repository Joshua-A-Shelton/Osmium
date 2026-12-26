#pragma once

// What a folder's session looks like while it isn't open (spec §10.7): the
// windows and how they're divided, the tabs in them, and the place in each
// file. Workspace makes one and puts everything back; the SessionStore keeps
// them as files.

#include "core/Json.h"
#include "editor/PaneLayout.h"
#include "editor/TextState.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <vector>

namespace osmium::editor {

enum class PanelKind : uint8_t
{
    Files,  // the opened folder's tree
    Search, // for a text, in all its files
    Problems, // that language servers have reported
    References, // to a name
    Plugins,
};

// Where a hidden panel was: in this pane, at that place among its tabs. If
// it was alone, the pane is hidden in its layout.
struct PanelPlace
{
    uint64_t pane = 0;
    size_t index = 0;
    bool operator==(const PanelPlace&) const = default;
};

// Rather than an offset, as the file may have changed when it's used.
struct TextPlace
{
    size_t line = 0;
    size_t column = 0;
    bool operator==(const TextPlace&) const = default;
};

struct SavedTab
{
    std::optional<PanelKind> panel; // or without one, a file:
    std::filesystem::path file;
    TextPlace caret; // only that of the primary cursor
    TextPlace anchor;
    ScrollPosition scroll;
    bool readOnly = false;
};

struct SavedPane
{
    uint64_t number = 0; // in its window's layout
    std::vector<SavedTab> tabs;
    size_t active = 0;          // which of them
    std::vector<size_t> recent; // the same, the most recently active first
};

struct WindowSize
{
    int width = 0; // in logical pixels, while it isn't maximized; 0 if it's not known
    int height = 0;
    bool maximized = false;
};

struct SavedWindow
{
    PaneLayout::Node layout;
    WindowSize size;
};

struct SavedSession
{
    std::vector<SavedWindow> windows; // the main one first
    std::vector<SavedPane> panes;     // of all of them
    std::vector<uint64_t> recentPanes;
    std::map<PanelKind, PanelPlace> panelPlaces;
    std::vector<std::filesystem::path> expandedFolders; // in the file tree
};

Json toJson(const SavedSession& session);
// Whatever makes no sense is left out.
SavedSession readSession(const Json& json);

} // namespace osmium::editor
