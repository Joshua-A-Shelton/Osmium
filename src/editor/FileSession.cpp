#include "editor/FileSession.h"

#include "core/File.h"
#include "core/Log.h"

#include <algorithm>
#include <format>
#include <string_view>
#include <vector>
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
    saysLoading = false;
    host.changed();
}

void FileSession::clearMessage()
{
    currentMessage.reset();
    saysLoading = false;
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

// --- Opening ------------------------------------------------------------------

void FileSession::open(const std::filesystem::path& path, std::function<void(uint64_t number)> shown, OpenAs how)
{
    uint64_t load = ++latestLoad; // even if it's open: it's the one wanted last
    if (File* file = findByPath(path))
    {
        uint64_t number = file->number;
        file->buffer.setReadOnly(file->buffer.isReadOnly() && how != OpenAs::Usual);
        host.show(number);
        if (shown)
        {
            shown(number);
        }
        return;
    }
    ++loading;
    showMessage(std::format("Loading {}…", pathText(path.filename())));
    saysLoading = true;
    host.runInBackground([this, path, load, columns = tabWidth, shown = std::move(shown), how]() -> std::function<void()> {
        // On a worker: `this` is only passed along, not used.
        Result<Document> loaded = loadDocument(path, columns);
        return [this, path, load, columns, shown, how, loaded = std::move(loaded)] {
            loadFinished(path, load, loaded, columns, shown, how);
        };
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

void FileSession::setInsertSpaces(bool on)
{
    insertSpaces = on;
    for (const std::unique_ptr<File>& file : fileList)
    {
        file->buffer.setSpacesUsually(on);
    }
}

void FileSession::loadFinished(const std::filesystem::path& path, uint64_t load, const Result<Document>& loaded,
                               size_t columns, const std::function<void(uint64_t)>& shown, OpenAs how)
{
    --loading;
    if (!loaded)
    {
        // The message names the file.
        logError("{}", loaded.error().message);
        showMessage(sentence(loaded.error().message), true);
        return;
    }
    if (load == latestLoad && saysLoading)
    {
        clearMessage(); // but not something else that was said meanwhile
    }
    File* file = findByPath(path);
    if (!file) // else it was opened twice before it had loaded
    {
        fileList.push_back(std::make_unique<File>(++lastNumber, *loaded, columns));
        fileList.back()->buffer.setTabWidth(tabWidth); // it may have changed meanwhile
        fileList.back()->buffer.setSpacesUsually(insertSpaces);
        fileList.back()->buffer.setReadOnly(how == OpenAs::ReadOnly);
        file = fileList.back().get();
        host.opened(file->number);
        host.watch();
        check(*file); // from when it was read until now, nobody watched
    }
    else if (how == OpenAs::Usual)
    {
        file->buffer.setReadOnly(false);
    }
    if (load == latestLoad)
    {
        host.show(file->number);
        if (shown)
        {
            shown(file->number);
        }
    }
    host.changed();
}

void FileSession::openAll(std::vector<ToOpen> files, std::function<void(std::span<const uint64_t> numbers)> done)
{
    if (files.empty())
    {
        done({});
        return;
    }
    struct Opening
    {
        std::vector<ToOpen> files;
        std::vector<Loaded> loaded;
        size_t left;
        std::function<void(std::span<const uint64_t>)> done;
    };
    size_t count = files.size();
    auto opening = std::make_shared<Opening>(std::move(files), std::vector<Loaded>(count), count, std::move(done));
    for (size_t i = 0; i < count; ++i)
    {
        host.runInBackground([this, opening, i, columns = tabWidth, round = openAllRound]() -> std::function<void()> {
            // On a worker: `files` is only read until all are done.
            auto loaded = std::make_shared<Loaded>(loadWithUnsaved(opening->files[i], columns));
            return [this, opening, i, columns, loaded, round] {
                if (round != openAllRound)
                {
                    return;
                }
                opening->loaded[i] = std::move(*loaded);
                if (--opening->left > 0)
                {
                    return;
                }
                std::vector<uint64_t> numbers;
                for (size_t file = 0; file < opening->files.size(); ++file)
                {
                    bool isNew = !findByPath(opening->files[file].path);
                    numbers.push_back(addLoaded(opening->files[file].path, opening->loaded[file], columns));
                    if (File* added = find(numbers.back()); added && isNew)
                    {
                        added->buffer.setReadOnly(opening->files[file].readOnly && !added->buffer.modified());
                    }
                }
                opening->done(numbers);
                host.watch();
                for (uint64_t number : numbers)
                {
                    if (File* file = find(number))
                    {
                        check(*file); // from when it was read until now, nobody watched
                    }
                }
                host.changed();
            };
        });
    }
}

FileSession::Loaded FileSession::loadWithUnsaved(const ToOpen& file, size_t columns)
{
    Loaded result;
    result.document = loadDocument(file.path, columns);
    if (!file.readUnsaved)
    {
        return result;
    }
    Result<UnsavedText> unsaved = file.readUnsaved();
    if (!unsaved)
    {
        logError("{}", unsaved.error().message);
        return result;
    }
    if (result.document)
    {
        result.changes = differences(result.document->text.text(), unsaved->text);
        result.diskChanged = !result.changes.empty() && hashOf(result.document->text) != unsaved->diskHash;
    }
    else
    {
        // It's gone, but its text isn't.
        logWarning("{}", result.document.error().message);
        result.document = Document{.path = file.path, .text = {}, .stamp = {}, .realPath = {}};
        result.document->encoding = unsaved->encoding.value_or(buffer::Encoding::Utf8);
        result.changes = differences("", unsaved->text);
        result.diskChanged = true;
    }
    result.unsaved = std::move(*unsaved);
    return result;
}

uint64_t FileSession::addLoaded(const std::filesystem::path& path, const Loaded& loaded, size_t columns)
{
    if (!loaded.document)
    {
        logWarning("{}", loaded.document.error().message);
        return 0;
    }
    File* file = findByPath(path);
    bool isNew = !file;
    if (isNew)
    {
        fileList.push_back(std::make_unique<File>(++lastNumber, *loaded.document, columns));
        file = fileList.back().get();
        file->buffer.setTabWidth(tabWidth); // it may have changed meanwhile
        file->buffer.setSpacesUsually(insertSpaces);
    }
    if (loaded.unsaved)
    {
        file->buffer.endTrying();
        std::vector<Replacement> edits =
            isNew ? loaded.changes : differences(file->buffer.text().text(), loaded.unsaved->text);
        if (!edits.empty())
        {
            file->buffer.edit(std::move(edits));
        }
        file->buffer.setEncoding(loaded.unsaved->encoding.value_or(file->buffer.encoding()));
        if (isNew && loaded.diskChanged)
        {
            // Not what the edits are based on, and that text is lost. With
            // theirs in its place, the next look finds the difference.
            file->onDisk.text = file->buffer.text();
            file->onDisk.stamp = {};
            file->buffer.setDiskMatches(false);
        }
    }
    return file->number;
}

// --- Saving -------------------------------------------------------------------

bool FileSession::refuses(const File& file)
{
    if (file.buffer.isReadOnly())
    {
        showMessage("This file is read-only", true);
    }
    return file.buffer.isReadOnly();
}

void FileSession::save(uint64_t number)
{
    if (File* file = find(number); file && !refuses(*file))
    {
        // If a Save As hasn't finished, the file is already on its way to
        // the new path: the old one must be left alone.
        const SaveRequest* pending = lastSaveOf(number);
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
        showMessage(std::format("Not saved: {} is open in another tab", pathText(path.filename())), true);
        return;
    }
    queueSave(*file, path);
}

void FileSession::queueSave(File& file, const std::filesystem::path& path)
{
    // To another path, it's been decided already what happens to a file there.
    bool overwrite = path != file.buffer.path();
    SaveRequest request{file.buffer.snapshotForSave(path), file.number, overwrite};
    // One still waiting its turn, for the same file: only the newer text
    // needs writing.
    if (saves.size() > 1 && saves.back().number == file.number && saves.back().snapshot.path == request.snapshot.path)
    {
        saves.back() = std::move(request);
        return;
    }
    saves.push_back(std::move(request));
    if (saves.size() == 1 && !changing)
    {
        writeNextSave();
    }
}

void FileSession::writeNextSave()
{
    const SaveRequest& next = saves.front();
    showMessage(std::format("Saving {}…", pathText(next.snapshot.path.filename())));
    // What should be there. Only now, as a save before this one changes it.
    std::optional<File::OnDisk> expected;
    File* file = find(next.number);
    if (file && !next.overwrite)
    {
        expected = file->onDisk;
    }
    host.runInBackground([this, request = next, expected]() -> std::function<void()> {
        // On a worker: the texts' nodes never change, so reading them here
        // while the main thread edits is safe (spec §7).
        Result<SaveResult> written = write(request, expected);
        return [this, written] { saveFinished(written); };
    });
}

Result<FileSession::SaveResult> FileSession::write(const SaveRequest& request,
                                                   const std::optional<File::OnDisk>& expected)
{
    const std::filesystem::path& path = request.snapshot.path;
    if (expected)
    {
        std::optional<FileStamp> stamp = fileStamp(path);
        if (stamp && stamp->exists && *stamp != expected->stamp)
        {
            // Written since, but perhaps with the same text.
            Result<std::vector<std::byte>> bytes = readFile(path);
            if (!bytes)
            {
                return std::unexpected(bytes.error());
            }
            std::string_view raw(reinterpret_cast<const char*>(bytes->data()), bytes->size());
            buffer::Encoding encoding = buffer::encodingOf(raw);
            std::string decoded;
            std::string_view text = buffer::decode(raw, encoding, decoded);
            if (!(encoding == expected->encoding && text == expected->text.text()) &&
                !(encoding == request.snapshot.encoding && text == request.snapshot.text.text()))
            {
                return SaveResult{.conflict = true, .stamp = {}, .realPath = {}};
            }
        }
    }
    std::vector<std::string_view> chunks = request.snapshot.text.chunks(0, request.snapshot.text.size());
    std::string converted;
    if (Result<void> written = writeFile(path, buffer::encode(chunks, request.snapshot.encoding, converted)); !written)
    {
        return std::unexpected(written.error());
    }
    std::error_code error;
    return SaveResult{.conflict = false,
                      .stamp = fileStamp(path).value_or(FileStamp{}),
                      .realPath = std::filesystem::canonical(path, error)};
}

void FileSession::saveFinished(const Result<SaveResult>& written)
{
    SaveRequest done = std::move(saves.front());
    saves.pop_front();
    if (written && written->conflict)
    {
        saveConflicts(std::move(done));
        return;
    }
    if (written)
    {
        if (File* file = find(done.number))
        {
            file->buffer.markSaved(done.snapshot);
            file->buffer.setReadOnly(false); // it's a copy, by Save As, if it was
            file->onDisk = {done.snapshot.text, written->stamp, written->realPath, file->onDisk.version + 1,
                            done.snapshot.encoding};
            host.watch();
        }
    }
    if (!saves.empty())
    {
        writeNextSave();
    }
    if (written)
    {
        if (saves.empty())
        {
            showMessage(std::format("Saved {}", pathText(done.snapshot.path.filename())));
        }
        host.changed();
        host.saved(done.snapshot.path);
    }
    else
    {
        dropDeparturesWith(done.number); // don't go on to close it, or to quit
        logError("{}", written.error().message);
        showMessage(sentence(written.error().message), true);
    }
    startNextChange();
    if (File* file = find(done.number))
    {
        check(*file); // that was put off meanwhile
    }
    continueDepartures();
}

void FileSession::saveConflicts(SaveRequest request)
{
    File* file = find(request.number);
    std::string name = pathText(request.snapshot.path.filename());
    bool overwrite = false;
    if (file && file->buffer.hasEdits())
    {
        file->buffer.setDiskMatches(false);
        host.changed();
        host.show(file->number);
        overwrite = host.askOverwrite(request.snapshot.path);
    }
    if (overwrite)
    {
        request.overwrite = true;
        saves.push_front(std::move(request));
        writeNextSave();
        return;
    }
    // Those still waiting were asked for before the answer.
    std::erase_if(saves, [&](const SaveRequest& save) { return save.number == request.number; });
    dropDeparturesWith(request.number);
    if (!saves.empty())
    {
        writeNextSave();
    }
    showMessage(std::format("Not saved: {} was changed by another program", name), true);
    startNextChange();
    if (file)
    {
        check(*file); // without edits, this takes over what's there
    }
    continueDepartures();
}

void FileSession::dropDeparturesWith(uint64_t number)
{
    std::erase_if(departures, [&](const Departure& d) { return std::ranges::contains(d.which(), number); });
}

// --- Changes on disk ------------------------------------------------------------

std::vector<std::filesystem::path> FileSession::foldersToWatch() const
{
    std::vector<std::filesystem::path> folders;
    for (const std::unique_ptr<File>& file : fileList)
    {
        for (const std::filesystem::path& path : {file->buffer.path(), file->onDisk.realPath})
        {
            if (!path.empty() && !std::ranges::contains(folders, path.parent_path()))
            {
                folders.push_back(path.parent_path());
            }
        }
    }
    return folders;
}

void FileSession::foldersChanged(std::span<const std::filesystem::path> folders)
{
    for (const std::unique_ptr<File>& file : fileList)
    {
        // One that's gone may be back, in a folder that's new itself.
        if (!file->onDisk.stamp.exists || std::ranges::contains(folders, file->buffer.path().parent_path()) ||
            std::ranges::contains(folders, file->onDisk.realPath.parent_path()))
        {
            check(*file);
        }
    }
}

void FileSession::check(File& file)
{
    if (file.checking)
    {
        file.checkAgain = true;
        return;
    }
    if (changing || lastSaveOf(file.number))
    {
        return; // once that's done
    }
    file.checking = true;
    host.runInBackground(
        [this, path = file.buffer.path(), known = file.onDisk, number = file.number, columns = tabWidth]() -> std::function<void()> {
            CheckResult found = look(path, known, columns);
            return [this, number, version = known.version, found = std::move(found)] { checked(number, version, found); };
        });
}

FileSession::CheckResult FileSession::look(const std::filesystem::path& path, const File::OnDisk& known, size_t columns)
{
    using Kind = CheckResult::Kind;
    CheckResult result;
    std::optional<FileStamp> stamp = fileStamp(path);
    if (!stamp)
    {
        return result;
    }
    result.stamp = *stamp;
    if (!stamp->exists || *stamp == known.stamp)
    {
        result.kind = stamp->exists ? Kind::Same : Kind::Gone;
        return result;
    }
    Result<Document> loaded = loadDocument(path, columns);
    if (!loaded)
    {
        return result;
    }
    result.document = std::move(*loaded);
    result.stamp = result.document.stamp;
    result.changes = differences(known.text.text(), result.document.text.text());
    bool isSame = result.changes.empty() && result.document.encoding == known.encoding;
    result.kind = isSame ? Kind::Same : Kind::Changed;
    return result;
}

void FileSession::checked(uint64_t number, uint64_t version, const CheckResult& found)
{
    File* file = find(number);
    if (!file)
    {
        return;
    }
    file->checking = false;
    bool again = std::exchange(file->checkAgain, false);
    if (file->onDisk.version != version || changing || lastSaveOf(number))
    {
        check(*file); // it was saved or renamed meanwhile, or is about to be
        return;
    }
    using Kind = CheckResult::Kind;
    Buffer& buffer = file->buffer;
    std::string name = pathText(buffer.path().filename());
    bool wasGone = !file->onDisk.stamp.exists;
    bool wasMatching = buffer.setDiskMatches(false);
    switch (found.kind)
    {
    case Kind::Unknown:
        buffer.setDiskMatches(wasMatching);
        break;
    case Kind::Same:
        file->onDisk.stamp = found.stamp;
        buffer.setDiskMatches(true);
        if (!wasMatching)
        {
            host.changed(); // it's as it was again
        }
        break;
    case Kind::Gone:
        file->onDisk.stamp = found.stamp;
        if (!wasGone)
        {
            showMessage(std::format("{} was deleted; it's still open here", name));
        }
        break;
    case Kind::Changed:
        if (!buffer.hasEdits())
        {
            buffer.reload(found.changes, found.document.encoding);
            // Shares what it can with the buffer, unlike the one just read.
            file->onDisk = {buffer.text(), found.stamp, found.document.realPath, version + 1, found.document.encoding};
            host.watch();
            host.changed();
        }
        else
        {
            // Not taken as what's on disk: the edits aren't based on it.
            file->onDisk.stamp.exists = true;
            if (wasMatching || wasGone) // said once, even if it goes on changing
            {
                showMessage(std::format("{} was changed by another program; saving will ask first", name));
            }
        }
        break;
    }
    if (again)
    {
        check(*file);
    }
}

// --- Changes of our own ---------------------------------------------------------

void FileSession::changeOnDisk(Job job)
{
    changes.push_back(std::move(job));
    startNextChange();
}

void FileSession::startNextChange()
{
    if (changing || changes.empty() || !saves.empty())
    {
        return;
    }
    changing = true;
    host.runInBackground([this, job = std::move(changes.front())]() -> std::function<void()> {
        return [this, finish = job()] {
            finish();
            changing = false;
            if (!saves.empty())
            {
                writeNextSave();
            }
            startNextChange();
            for (const std::unique_ptr<File>& file : fileList)
            {
                check(*file); // that was put off, for any of them
            }
        };
    });
    changes.pop_front();
}

void FileSession::renamed(const std::filesystem::path& from, const std::filesystem::path& to)
{
    auto moved = [&](const std::filesystem::path& path) {
        return path == from ? to : to / path.lexically_relative(from);
    };
    for (const std::unique_ptr<File>& file : fileList)
    {
        if (isWithin(file->buffer.path(), from))
        {
            file->buffer.setPath(moved(file->buffer.path()));
            std::error_code error;
            file->onDisk.realPath = std::filesystem::canonical(file->buffer.path(), error);
            ++file->onDisk.version; // what's being looked at now is the old path
        }
    }
    for (SaveRequest& save : saves)
    {
        if (isWithin(save.snapshot.path, from))
        {
            save.snapshot.path = moved(save.snapshot.path);
        }
    }
    host.watch();
    host.changed();
}

void FileSession::changeEncoding(uint64_t number, buffer::Encoding encoding)
{
    File* file = find(number);
    if (!file || file->buffer.encoding() == encoding || refuses(*file))
    {
        return;
    }
    host.runInBackground([this, number, encoding, from = file->buffer.encoding(),
                          text = file->buffer.text()]() -> std::function<void()> {
        bool possible = buffer::canConvert(text.chunks(0, text.size()), from, encoding);
        return [this, number, encoding, from, possible] {
            File* changed = find(number);
            if (!changed || changed->buffer.encoding() != from)
            {
                return;
            }
            if (!possible)
            {
                showMessage(std::format("{} has damaged characters in it, which would be lost in {}",
                                        pathText(changed->buffer.path().filename()), buffer::encodingName(encoding)),
                            true);
                return;
            }
            changed->buffer.setEncoding(encoding);
            host.changed();
        };
    });
}

// --- Closing and quitting -----------------------------------------------------

void FileSession::close(uint64_t number)
{
    std::erase_if(fileList, [&](const std::unique_ptr<File>& file) { return file->number == number; });
    host.watch();
    host.changed();
}

void FileSession::whenHandled(uint64_t number, std::function<void()> proceed)
{
    depart({number, [number] { return std::vector<uint64_t>{number}; }, std::move(proceed), {}});
}

void FileSession::whenHandled(uint64_t key, std::function<std::vector<uint64_t>()> which,
                              std::function<void()> proceed)
{
    depart({key, std::move(which), std::move(proceed), {}});
}

void FileSession::whenAllHandled(std::function<void()> proceed)
{
    auto all = [this] {
        std::vector<uint64_t> numbers;
        for (const std::unique_ptr<File>& file : fileList)
        {
            numbers.push_back(file->number);
        }
        return numbers;
    };
    depart({0, all, std::move(proceed), {}});
}

void FileSession::depart(Departure departure)
{
    // Asked for twice while the first waits for a save: one is enough.
    auto waiting = std::ranges::find(departures, departure.key, &Departure::key);
    if (waiting != departures.end())
    {
        waiting->proceed = std::move(departure.proceed);
        return;
    }
    departures.push_back(std::move(departure));
    continueDepartures();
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
    for (uint64_t number : departure.which())
    {
        File* file = find(number);
        if (!file)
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
        host.show(file->number); // so it's clear which file the question is about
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
        std::string name = pathText(path.filename());
        std::string folder = pathText(path.parent_path().filename());
        names.push_back(same > 1 && !folder.empty() ? std::format("{} ({})", name, folder) : name);
    }
    return names;
}

} // namespace osmium::editor
