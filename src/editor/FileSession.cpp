#include "editor/FileSession.h"

#include "core/File.h"
#include "core/Log.h"

#include <algorithm>
#include <format>
#include <string_view>
#include <system_error>
#include <utility>

namespace osmium::editor {

namespace {

bool samePath(const std::filesystem::path& a, const std::filesystem::path& b)
{
    // Links and different spellings lead to one file. That needs both to
    // exist; otherwise the paths themselves decide.
    std::error_code error;
    bool same = std::filesystem::equivalent(a, b, error);
    return !error ? same : a.lexically_normal() == b.lexically_normal();
}

} // namespace

FileSession::FileSession(Host sessionHost, size_t columnsPerTab)
    : host(std::move(sessionHost)), tabWidth(columnsPerTab)
{
}

void FileSession::showMessage(std::string text, bool isError)
{
    currentMessage = Message{std::move(text), isError};
    host.changed();
}

void FileSession::clearMessage()
{
    currentMessage.reset();
}

// --- The open files -----------------------------------------------------------

FileSession::File* FileSession::find(uint64_t number) const
{
    auto found = std::find_if(fileList.begin(), fileList.end(), [&](const auto& f) { return f->number == number; });
    return found != fileList.end() ? found->get() : nullptr;
}

const FileSession::SaveRequest* FileSession::lastSaveOf(uint64_t number) const
{
    auto found = std::find_if(saves.rbegin(), saves.rend(), [&](const SaveRequest& s) { return s.number == number; });
    return found != saves.rend() ? &*found : nullptr;
}

FileSession::File* FileSession::findByPath(const std::filesystem::path& path) const
{
    for (const std::unique_ptr<File>& file : fileList)
    {
        const SaveRequest* save = lastSaveOf(file->number); // a Save As on its way there counts
        if (samePath(file->buffer.path(), path) || (save && samePath(save->snapshot.path, path)))
        {
            return file.get();
        }
    }
    return nullptr;
}

Buffer* FileSession::activeBuffer() const
{
    File* file = find(active);
    return file ? &file->buffer : nullptr;
}

void FileSession::setActive(uint64_t number)
{
    if (number != active)
    {
        active = number;
        host.activeChanged();
        host.changed();
    }
}

void FileSession::activate(uint64_t number)
{
    if (find(number))
    {
        setActive(number);
        finishSwitch();
    }
}

void FileSession::switchRecent(bool forward)
{
    if (recent.size() < 2)
    {
        return;
    }
    size_t at = static_cast<size_t>(std::find(recent.begin(), recent.end(), active) - recent.begin());
    size_t step = forward ? 1 : recent.size() - 1;
    setActive(recent[(at + step) % recent.size()]);
}

void FileSession::finishSwitch()
{
    auto found = std::find(recent.begin(), recent.end(), active);
    if (found != recent.end())
    {
        std::rotate(recent.begin(), found, found + 1); // to the front
    }
}

void FileSession::remove(uint64_t number)
{
    auto found = std::find_if(fileList.begin(), fileList.end(), [&](const auto& f) { return f->number == number; });
    if (found == fileList.end())
    {
        return;
    }
    fileList.erase(found);
    std::erase(recent, number);
    if (active == number)
    {
        setActive(recent.empty() ? 0 : recent.front());
    }
    else
    {
        host.changed();
    }
}

// --- Opening ------------------------------------------------------------------

void FileSession::open(const std::filesystem::path& path)
{
    uint64_t load = ++latestLoad; // even if it's open: it's the one wanted last
    if (File* file = findByPath(path))
    {
        activate(file->number);
        return;
    }
    showMessage(std::format("Loading {}…", path.filename().string()));
    host.runInBackground([this, path, load, columns = tabWidth]() -> std::function<void()> {
        // On a worker: `this` is only passed along, not used.
        Result<Document> loaded = loadDocument(path, columns);
        return [this, path, load, columns, loaded = std::move(loaded)] { loadFinished(path, load, loaded, columns); };
    });
}

void FileSession::setTabWidth(size_t columns)
{
    tabWidth = columns;
    for (const std::unique_ptr<File>& file : fileList)
    {
        file->buffer.setTabWidth(columns);
    }
}

void FileSession::loadFinished(const std::filesystem::path& path, uint64_t load, const Result<Document>& loaded,
                               size_t columns)
{
    if (!loaded)
    {
        // The message names the file.
        logError("{}", loaded.error().message);
        showMessage(sentence(loaded.error().message), true);
        return;
    }
    if (load == latestLoad)
    {
        clearMessage(); // no longer loading
    }
    File* file = findByPath(path);
    if (!file) // else it was opened twice before it had loaded
    {
        fileList.push_back(std::make_unique<File>(++lastNumber, Buffer(*loaded, columns)));
        fileList.back()->buffer.setTabWidth(tabWidth); // it may have changed meanwhile
        file = fileList.back().get();
        recent.push_back(file->number);
    }
    if (load == latestLoad)
    {
        activate(file->number);
    }
    host.changed();
}

// --- Saving -------------------------------------------------------------------

void FileSession::save()
{
    if (File* file = find(active))
    {
        // If a Save As hasn't finished, the file is already on its way to
        // the new path: the old one must be left alone.
        const SaveRequest* pending = lastSaveOf(active);
        queueSave(*file, pending ? pending->snapshot.path : file->buffer.path());
    }
}

void FileSession::saveAs(uint64_t number, const std::filesystem::path& path)
{
    File* file = find(number);
    if (!file)
    {
        showMessage("Not saved: the file was closed meanwhile", true);
        return;
    }
    if (File* other = findByPath(path); other && other != file)
    {
        // Two tabs on one file would overwrite each other's changes.
        showMessage(std::format("Not saved: {} is open in another tab", path.filename().string()), true);
        return;
    }
    queueSave(*file, path);
}

void FileSession::queueSave(File& file, const std::filesystem::path& path)
{
    SaveRequest request{file.buffer.snapshotForSave(path), file.number};
    // One still waiting its turn, for the same file: only the newer text
    // needs writing.
    if (saves.size() > 1 && saves.back().number == file.number && saves.back().snapshot.path == request.snapshot.path)
    {
        saves.back() = std::move(request);
        return;
    }
    saves.push_back(std::move(request));
    if (saves.size() == 1)
    {
        writeNextSave();
    }
}

void FileSession::writeNextSave()
{
    const Buffer::SaveSnapshot& next = saves.front().snapshot;
    showMessage(std::format("Saving {}…", next.path.filename().string()));
    host.runInBackground([this, snapshot = next]() -> std::function<void()> {
        // On a worker: the snapshot's nodes never change, so reading them
        // here while the main thread edits is safe (spec §7).
        std::vector<std::string_view> chunks = snapshot.text.chunks(0, snapshot.text.size());
        Result<void> written = writeFile(snapshot.path, chunks);
        return [this, written] { saveFinished(written); };
    });
}

void FileSession::saveFinished(const Result<void>& written)
{
    SaveRequest done = std::move(saves.front());
    saves.pop_front();
    if (!saves.empty())
    {
        writeNextSave();
    }
    if (written)
    {
        if (File* file = find(done.number))
        {
            file->buffer.markSaved(done.snapshot);
        }
        if (saves.empty())
        {
            showMessage(std::format("Saved {}", done.snapshot.path.filename().string()));
        }
        host.changed();
        host.saved(done.snapshot.path);
    }
    else
    {
        // Not saved: don't go on to close it, or to quit.
        std::erase_if(departures, [&](const Departure& d) { return d.number == done.number || d.number == 0; });
        logError("{}", written.error().message);
        showMessage(sentence(written.error().message), true);
    }
    continueDepartures();
}

// --- Closing and quitting -----------------------------------------------------

void FileSession::close(uint64_t number)
{
    if (find(number))
    {
        depart({number, [this, number] { remove(number); }, {}});
    }
}

void FileSession::whenAllHandled(std::function<void()> proceed)
{
    depart({0, std::move(proceed), {}});
}

void FileSession::depart(Departure departure)
{
    // Asked for twice while the first waits for a save: once is enough.
    bool waiting = std::any_of(departures.begin(), departures.end(),
                               [&](const Departure& d) { return d.number == departure.number; });
    if (!waiting)
    {
        departures.push_back(std::move(departure));
        continueDepartures();
    }
}

void FileSession::continueDepartures()
{
    // Taken out while they're looked at, since proceeding or asking can
    // change the list.
    std::vector<Departure> current = std::exchange(departures, {});
    for (Departure& departure : current)
    {
        switch (handleChanges(departure))
        {
        case Handled::Yes: departure.proceed(); break;
        case Handled::Waiting: departures.push_back(std::move(departure)); break;
        case Handled::Cancelled: break;
        }
    }
}

FileSession::Handled FileSession::handleChanges(Departure& departure)
{
    bool waiting = false;
    for (const std::unique_ptr<File>& file : fileList)
    {
        if (departure.number != 0 && departure.number != file->number)
        {
            continue;
        }
        if (lastSaveOf(file->number))
        {
            waiting = true; // once it's done there may be nothing to ask
            continue;
        }
        std::pair<uint64_t, uint64_t> version(file->number, file->buffer.version());
        bool discarded = std::find(departure.discarded.begin(), departure.discarded.end(), version) !=
                         departure.discarded.end();
        if (!file->buffer.modified() || discarded)
        {
            continue;
        }
        activate(file->number); // so it's clear which file the question is about
        switch (host.askUnsaved(file->buffer.path()))
        {
        case UnsavedChoice::Save:
            queueSave(*file, file->buffer.path());
            waiting = true;
            break;
        case UnsavedChoice::Discard:
            departure.discarded.push_back(version);
            break;
        case UnsavedChoice::Cancel:
            return Handled::Cancelled;
        }
    }
    return waiting ? Handled::Waiting : Handled::Yes;
}

std::vector<std::string> shortNames(std::span<const std::filesystem::path> paths)
{
    std::vector<std::string> names;
    for (const std::filesystem::path& path : paths)
    {
        auto same = std::count_if(paths.begin(), paths.end(), [&](const std::filesystem::path& other) {
            return other.filename() == path.filename();
        });
        std::string name = path.filename().string();
        std::string folder = path.parent_path().filename().string();
        names.push_back(same > 1 && !folder.empty() ? std::format("{} ({})", name, folder) : name);
    }
    return names;
}

} // namespace osmium::editor
