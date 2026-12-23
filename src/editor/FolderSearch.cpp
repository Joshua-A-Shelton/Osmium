#include "editor/FolderSearch.h"

#include "core/File.h"

#include <algorithm>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace osmium::editor {

namespace {

// Without a letter typed for so long, the search starts.
constexpr std::chrono::milliseconds typingPause{120};
// A job searches files for so long, and then the next one goes on. So other
// jobs, such as opening a file, never wait long.
constexpr std::chrono::milliseconds jobTime{30};
// Nobody looks through more, and they take memory.
constexpr size_t mostFound = 100'000;

std::filesystem::path pathIn(const std::filesystem::path& folder, std::string_view listed)
{
    return folder / std::u8string(listed.begin(), listed.end());
}

} // namespace

// A search, shared by its jobs.
struct FolderSearch::Run
{
    buffer::SearchQuery query;
    std::filesystem::path folder;
    std::shared_ptr<const project::FileList> files;
    std::unordered_map<std::string, buffer::Rope> open; // texts of open files, by their paths as listed
    std::atomic<size_t> next = 0;  // the first file no job has taken
    std::atomic<size_t> count = 0; // of matches
    std::atomic<bool> cancelled = false;

    // The main thread's.
    size_t jobs = 0; // under way
    size_t missed = 0;
    bool isShown = false;

    bool isOver() const
    {
        return next >= files->size() || count >= mostFound;
    }
};

std::filesystem::path FolderSearch::Results::pathOf(const project::FileMatches& file) const
{
    return pathIn(folder, (*files)[file.index]);
}

FolderSearch::FolderSearch(Host searchHost, const FileSession& openFiles)
    : host(std::move(searchHost)), session(openFiles)
{
}

FolderSearch::~FolderSearch()
{
    stop();
}

void FolderSearch::setFolder(const std::filesystem::path& path)
{
    folder = path;
    listed = nullptr;
    start();
}

// --- Searching --------------------------------------------------------------------

void FolderSearch::setQuery(const buffer::SearchQuery& query)
{
    if (query == wanted)
    {
        return;
    }
    wanted = query;
    stop();
    due = Clock::now() + typingPause;
    if (wanted.text.empty())
    {
        start(); // there's nothing to wait for
    }
}

void FolderSearch::stop()
{
    if (current)
    {
        std::exchange(current, nullptr)->cancelled = true;
    }
}

void FolderSearch::start()
{
    stop();
    due.reset();
    if (wanted.text.empty() || folder.empty() || !buffer::QueryCheck().problem(wanted).empty())
    {
        shown = {};
        shown.query = wanted;
        shown.isDone = true;
        searched.clear();
        rowsChanged();
        return;
    }
    current = std::make_shared<Run>();
    current->query = wanted;
    current->folder = folder;
    searched.clear();
    for (const std::unique_ptr<FileSession::File>& file : session.files())
    {
        const std::filesystem::path& path = file->buffer.path();
        if (isWithin(path, folder))
        {
            current->open.emplace(project::listedPath(path, folder), file->buffer.text());
            searched[file->number] = {path, file->buffer.version()};
        }
    }
    if (listed)
    {
        current->files = listed;
        launch(current);
        return;
    }
    host.runInBackground([this, run = current, userFile = host.userIgnoreFile]() -> std::function<void()> {
        // On a worker: `this` is only passed along, not used.
        run->files = std::make_shared<const project::FileList>(project::listFiles(run->folder, userFile, run->cancelled));
        return [this, run] {
            if (!run->cancelled)
            {
                listed = run->files;
                launch(run);
            }
        };
    });
    host.changed();
}

void FolderSearch::launch(const std::shared_ptr<Run>& run)
{
    // At least one, even without files: that ends the search.
    run->jobs = std::clamp<size_t>(run->files->size(), 1, std::max<size_t>(host.workers, 1));
    for (size_t i = 0; i < run->jobs; ++i)
    {
        submit(run);
    }
    host.changed();
}

void FolderSearch::submit(const std::shared_ptr<Run>& run)
{
    host.runInBackground([this, run]() -> std::function<void()> {
        buffer::Searcher searcher(run->query);
        std::vector<project::FileMatches> found;
        size_t missed = 0;
        Clock::time_point end = Clock::now() + jobTime;
        while (!run->cancelled && !run->isOver() && Clock::now() < end)
        {
            size_t index = run->next++;
            if (index >= run->files->size())
            {
                break; // another job took the last one
            }
            std::string_view path = (*run->files)[index];
            auto open = run->open.find(std::string(path));
            project::SearchedFile file =
                open != run->open.end()
                    ? project::SearchedFile{project::findInText(open->second.text(), searcher, run->cancelled, mostFound)}
                    : project::searchFile(pathIn(run->folder, path), searcher, run->cancelled, mostFound);
            missed += file.isMissed ? 1 : 0;
            if (!file.found.lines.empty())
            {
                run->count += file.found.matches.size();
                file.found.index = index;
                found.push_back(std::move(file.found));
            }
        }
        return [this, run, missed, found = std::move(found)] {
            if (run->cancelled)
            {
                return;
            }
            run->missed += missed;
            bool goesOn = !run->isOver();
            run->jobs -= goesOn ? 0 : 1;
            bool isDone = run->jobs == 0;
            if (!run->isShown && (!found.empty() || isDone))
            {
                run->isShown = true;
                shown = {.query = run->query, .folder = run->folder, .files = run->files, .found = {}};
                collapsed.clear();
                selection = {};
            }
            for (const project::FileMatches& file : found)
            {
                add(file);
            }
            if (goesOn)
            {
                submit(run);
            }
            if (isDone)
            {
                shown.missed = run->missed;
                shown.isCut = run->count >= mostFound || run->files->isCut;
                shown.isDone = true;
                current = nullptr;
                update(); // what was edited meanwhile
            }
            if (!found.empty() || isDone)
            {
                rowsChanged();
            }
        };
    });
}

// Puts it in its place, instead of what was found there before.
void FolderSearch::add(project::FileMatches found)
{
    auto at = std::ranges::lower_bound(shown.found, found.index, {}, &project::FileMatches::index);
    if (at != shown.found.end() && at->index == found.index)
    {
        shown.matchCount -= at->matches.size();
        at = shown.found.erase(at);
    }
    if (!found.lines.empty())
    {
        shown.matchCount += found.matches.size();
        shown.found.insert(at, std::move(found));
    }
}

// --- Open files -------------------------------------------------------------------

void FolderSearch::update()
{
    if (current || searchingAgain || !shown.isDone || !shown.files)
    {
        return;
    }
    // One at a time: there's another update after each.
    for (const std::unique_ptr<FileSession::File>& file : session.files())
    {
        const std::filesystem::path& path = file->buffer.path();
        auto known = searched.find(file->number);
        bool isSame = known != searched.end() && known->second.version == file->buffer.version() &&
                      known->second.path == path;
        if (!isSame && isWithin(path, shown.folder))
        {
            searched[file->number] = {path, file->buffer.version()};
            searchAgain(path, file->buffer.text());
            return;
        }
    }
    auto closed = std::ranges::find_if(searched, [&](const auto& each) { return !session.find(each.first); });
    if (closed != searched.end())
    {
        std::filesystem::path path = closed->second.path;
        searched.erase(closed);
        searchAgain(path, std::nullopt); // its edits may have been given up
    }
}

// `text`: of an open file.
void FolderSearch::searchAgain(const std::filesystem::path& path, std::optional<buffer::Rope> text)
{
    searchingAgain = true;
    host.runInBackground([this, path, text = std::move(text), query = shown.query, files = shown.files,
                          name = project::listedPath(path, shown.folder)]() -> std::function<void()> {
        const std::atomic<bool> never = false;
        size_t index = 0;
        while (index < files->size() && (*files)[index] != name)
        {
            ++index;
        }
        project::FileMatches found;
        if (index < files->size())
        {
            buffer::Searcher searcher(query);
            found = text ? project::findInText(text->text(), searcher, never, mostFound)
                         : project::searchFile(path, searcher, never, mostFound).found;
            found.index = index;
        }
        return [this, query, files, index, found = std::move(found)] {
            searchingAgain = false;
            if (shown.files == files && shown.query == query && shown.isDone && index < files->size())
            {
                add(found);
                rowsChanged();
            }
            update();
        };
    });
}

// --- Rows -------------------------------------------------------------------------

void FolderSearch::rowsChanged()
{
    rowStarts.clear();
    host.changed();
}

const std::vector<size_t>& FolderSearch::firstRows() const
{
    if (rowStarts.empty())
    {
        size_t rows = 0;
        for (const project::FileMatches& file : shown.found)
        {
            rowStarts.push_back(rows);
            rows += 1 + (isCollapsed(file) ? 0 : file.lines.size());
        }
        rowStarts.push_back(rows);
    }
    return rowStarts;
}

size_t FolderSearch::rowCount() const
{
    return firstRows().back();
}

FolderSearch::Row FolderSearch::row(size_t index) const
{
    const std::vector<size_t>& starts = firstRows();
    size_t file = static_cast<size_t>(std::ranges::upper_bound(starts, index) - starts.begin()) - 1;
    size_t below = index - starts[file];
    return {&shown.found[file], below > 0 ? std::optional(below - 1) : std::nullopt};
}

FolderSearch::Place FolderSearch::placeOf(size_t index) const
{
    Row at = row(index);
    return {at.file->index, at.line ? std::optional(at.file->lines[*at.line].number) : std::nullopt};
}

// If it's gone, the next one.
size_t FolderSearch::rowOf(const Place& place) const
{
    auto file = std::ranges::lower_bound(shown.found, place.file, {}, &project::FileMatches::index);
    size_t start = firstRows()[static_cast<size_t>(file - shown.found.begin())];
    if (file != shown.found.end() && file->index == place.file && place.line && !isCollapsed(*file))
    {
        auto line = std::ranges::lower_bound(file->lines, *place.line, {}, &project::FoundLine::number);
        start += 1 + static_cast<size_t>(line - file->lines.begin());
    }
    return std::min(start, rowCount() - std::min<size_t>(rowCount(), 1));
}

size_t FolderSearch::selected() const
{
    return rowOf(selection);
}

void FolderSearch::select(size_t index)
{
    if (index < rowCount())
    {
        selection = placeOf(index);
        host.changed();
    }
}

void FolderSearch::moveSelection(long rows)
{
    long last = static_cast<long>(rowCount()) - 1;
    select(static_cast<size_t>(std::clamp(static_cast<long>(selected()) + rows, 0L, std::max(last, 0L))));
}

bool FolderSearch::isCollapsed(const project::FileMatches& file) const
{
    return std::ranges::binary_search(collapsed, file.index);
}

void FolderSearch::toggle(size_t index)
{
    size_t file = row(index).file->index;
    auto at = std::ranges::lower_bound(collapsed, file);
    at != collapsed.end() && *at == file ? collapsed.erase(at) : collapsed.insert(at, file);
    rowsChanged();
}

void FolderSearch::removeSelected()
{
    if (rowCount() == 0)
    {
        return;
    }
    Row removed = row(selected());
    project::FileMatches file = *removed.file;
    if (!removed.line)
    {
        file.lines.clear(); // which leaves it out
        file.matches.clear();
        add(std::move(file));
        rowsChanged();
        return;
    }
    // Rebuilt without that line.
    selection = placeOf(selected());
    project::FileMatches kept;
    kept.index = file.index;
    for (size_t i = 0; i < file.lines.size(); ++i)
    {
        if (i != *removed.line)
        {
            project::FoundLine line = file.lines[i];
            line.textStart = static_cast<uint32_t>(kept.text.size());
            line.firstMatch = static_cast<uint32_t>(kept.matches.size());
            kept.lines.push_back(line);
            kept.text += file.textOf(i);
            std::span<const TextRange> matches = file.matchesOf(i);
            kept.matches.insert(kept.matches.end(), matches.begin(), matches.end());
        }
    }
    add(std::move(kept));
    rowsChanged();
}

bool FolderSearch::selectNextLine(bool forward)
{
    size_t rows = rowCount();
    size_t at = rows > 0 ? selected() : 0;
    for (size_t step = 0; step < rows; ++step)
    {
        at = (at + (forward ? 1 : rows - 1)) % rows;
        if (row(at).line)
        {
            select(at);
            return true;
        }
    }
    // The one there is may be selected already.
    return rows > 0 && row(selected()).line;
}

} // namespace osmium::editor
