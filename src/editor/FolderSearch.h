#pragma once

// Finds a text in all files of the folder that's open (spec §10.6): what the
// Search panel shows.
//
// The files are searched by several workers at once, a few at a time, and
// what they find is added as it comes, in the file tree's order. A new
// search stops the one before, whose results stay until there are others.
//
// Files that are open here are searched as they are in the editor. When one
// of them is edited, it's searched again by itself.

#include "buffer/Rope.h"
#include "buffer/TextSearch.h"
#include "editor/FileSession.h"
#include "project/FileList.h"
#include "project/FileSearch.h"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace osmium::editor {

class FolderSearch
{
public:
    // A job runs on another thread and returns what to do with its result,
    // which then runs on the main thread, but not after this is gone.
    using Job = std::function<std::function<void()>()>;
    using Clock = std::chrono::steady_clock;

    struct Host
    {
        std::function<void(Job)> runInBackground;
        std::function<void()> changed; // there's something new to see
        std::filesystem::path userIgnoreFile; // see project::Project
        size_t workers = 1;                   // that may search at the same time
    };

    struct Results
    {
        buffer::SearchQuery query;
        std::filesystem::path folder;
        std::shared_ptr<const project::FileList> files; // of which there are matches in `found`
        std::vector<project::FileMatches> found;          // in order
        size_t matchCount = 0;
        size_t missed = 0;   // files that couldn't be searched
        bool isCut = false;  // there are more matches, or files
        bool isDone = false; // else there may be more to come

        std::filesystem::path pathOf(const project::FileMatches& file) const;
    };

    FolderSearch(Host host, const FileSession& session);
    ~FolderSearch();
    FolderSearch(const FolderSearch&) = delete; // jobs refer back to it
    FolderSearch& operator=(const FolderSearch&) = delete;

    void setFolder(const std::filesystem::path& folder);
    bool hasFolder() const
    {
        return !folder.empty();
    }

    // --- Searching ---
    const buffer::SearchQuery& query() const
    {
        return wanted;
    }
    // Searches for this soon: once the user stops typing for a moment.
    void setQuery(const buffer::SearchQuery& query);
    // When to call startDue(). Nothing if there's nothing to start.
    std::optional<Clock::time_point> startsAt() const
    {
        return due;
    }
    void startDue()
    {
        start();
    }
    // Lists the folder's files again with the next search: there may be others.
    void listAgain()
    {
        listed = nullptr;
    }
    void start(); // now
    // Files may have been opened, edited or closed.
    void update();

    const Results& results() const
    {
        return shown;
    }
    // Whether the results are all there are for the query as it is now.
    bool isReady() const
    {
        return !due && !current && shown.isDone && shown.query == wanted;
    }

    // --- The results as rows: each file, and below it its lines ---
    struct Row
    {
        const project::FileMatches* file;
        std::optional<size_t> line; // among FileMatches::lines; none: the file itself
    };
    size_t rowCount() const;
    Row row(size_t index) const;
    size_t selected() const; // stays on the same line when others come or go
    void select(size_t row);
    void moveSelection(long rows);
    bool isCollapsed(const project::FileMatches& file) const;
    void toggle(size_t row); // shows or hides a file's lines
    // Leaves out the selected line or file, so it isn't replaced either.
    void removeSelected();
    // Selects the next or previous line, going round at the end. False if
    // there are none.
    bool selectNextLine(bool forward);

private:
    struct Run;
    void launch(const std::shared_ptr<Run>& run);
    void submit(const std::shared_ptr<Run>& run);
    void stop();
    void add(project::FileMatches found);
    void searchAgain(const std::filesystem::path& path, std::optional<buffer::Rope> text);
    void rowsChanged();

    // A row, whatever the others are: which file in the list, and which of
    // its lines.
    struct Place
    {
        size_t file = 0;
        std::optional<uint32_t> line;
    };
    Place placeOf(size_t row) const;
    size_t rowOf(const Place& place) const;
    const std::vector<size_t>& firstRows() const;

    Host host;
    const FileSession& session;
    std::filesystem::path folder; // empty: none is open
    buffer::SearchQuery wanted;
    std::optional<Clock::time_point> due;
    std::shared_ptr<const project::FileList> listed; // null: to be listed
    std::shared_ptr<Run> current;                    // the search that's under way
    Results shown;

    // The open files, by number, as they were when they were searched.
    struct Searched
    {
        std::filesystem::path path;
        uint64_t version;
    };
    std::map<uint64_t, Searched> searched;
    bool searchingAgain = false; // one of them

    std::vector<size_t> collapsed; // files, by their index in the list; sorted
    Place selection;
    mutable std::vector<size_t> rowStarts; // each file's row, and the number of all; empty: to be counted
};

} // namespace osmium::editor
