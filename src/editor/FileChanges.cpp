#include "editor/FileChanges.h"

#include "core/File.h"
#include "core/Log.h"
#include "editor/TextState.h"

#include <format>
#include <utility>

namespace osmium::editor {

namespace {

// Files done by one job. Between two, saves have their turn.
constexpr size_t filesInJob = 32;

// The edits that made the new text of the old one, or for undo, the other way.
std::vector<ReplacedText> editsOf(const project::Replaced& replaced, bool isUndo)
{
    std::vector<ReplacedText> edits;
    int64_t shift = 0; // of what comes after, in the text that's being made
    for (const project::Replaced::Place& place : replaced.places)
    {
        size_t removed = isUndo ? place.newLength : place.oldLength;
        size_t inserted = isUndo ? place.oldLength : place.newLength;
        edits.push_back({static_cast<size_t>(static_cast<int64_t>(place.offset) + shift), removed, inserted});
        shift += isUndo ? static_cast<int64_t>(inserted) - static_cast<int64_t>(removed) : 0;
    }
    return edits;
}

// Many edits in a text are made as fewer, larger ones. Then the ranges in it can't
// follow by themselves.
void follow(FileSession::File& file, std::vector<TextRange> references, const std::vector<ReplacedText>& edits)
{
    for (TextRange& range : references)
    {
        for (const ReplacedText& edit : edits)
        {
            range = rangeAfter(range, edit.offset, edit.removed, edit.inserted);
        }
    }
    file.references.set(std::move(references));
}

} // namespace

std::string counted(size_t count, std::string_view one, std::string_view several)
{
    return std::format("{} {}", count, count == 1 ? one : several);
}

std::string whatWasLeft(const FileChanges::Outcome& outcome)
{
    std::string text;
    if (outcome.changed > 0)
    {
        text += std::format(". {} left alone, changed meanwhile", counted(outcome.changed, "file was", "files were"));
    }
    if (outcome.failed > 0)
    {
        text += std::format(". {} failed: {}", counted(outcome.failed, "file", "files"), outcome.firstError);
    }
    return text;
}

FileSession::File* openFileAt(const FileSession& session, const std::filesystem::path& path)
{
    // By the text of the path: one that was opened through a link is found
    // out by the session, which sees that it changed on disk.
    for (const std::unique_ptr<FileSession::File>& file : session.files())
    {
        if (file->buffer.path() == path)
        {
            return file.get();
        }
    }
    return nullptr;
}

FileChanges::FileChanges(Host changesHost, FileSession& openFiles) : host(std::move(changesHost)), session(openFiles)
{
}

void FileChanges::start(std::vector<Item> items, Change wantedChange)
{
    std::vector<Changed> wanted;
    for (Item& item : items)
    {
        wanted.push_back({.item = std::move(item)});
    }
    change = std::move(wantedChange);
    begin(false, std::move(wanted));
}

void FileChanges::undo()
{
    if (canUndo())
    {
        begin(true, std::exchange(undoable, {}));
    }
}

void FileChanges::begin(bool undoing, std::vector<Changed> wanted)
{
    running = true;
    undoable.clear();
    files = std::move(wanted);
    position = 0;
    done.clear();
    outcome = {.isUndo = undoing, .firstError = {}};
    next();
}

// --- One file after another -------------------------------------------------------

void FileChanges::count(Changed&& file, bool isDone)
{
    if (isDone)
    {
        done.push_back(std::move(file));
    }
    else
    {
        ++outcome.changed;
    }
}

void FileChanges::next()
{
    std::vector<Changed> onDisk;
    while (position < files.size() && onDisk.size() < filesInJob)
    {
        // Only now, as files are opened and closed meanwhile.
        Changed& file = files[position++];
        Result result = outcome.isUndo ? undoInEditor(file) : changeInEditor(file);
        if (result == Result::OnDisk)
        {
            onDisk.push_back(std::move(file));
        }
        else
        {
            count(std::move(file), result == Result::Done);
        }
    }
    if (onDisk.empty())
    {
        finish();
        return;
    }
    if (files.size() > filesInJob)
    {
        host.progress(outcome.isUndo, position, files.size());
    }
    session.changeOnDisk([this, isUndo = outcome.isUndo, change = change, batch = std::move(onDisk)]() mutable
                             -> std::function<void()> {
        // On a worker: `this` is only passed along, not used.
        std::vector<bool> isDone;
        std::vector<std::string> errors;
        for (Changed& file : batch)
        {
            isDone.push_back(false);
            if (isUndo)
            {
                osmium::Result<bool> restored = project::restoreFile(file.item.path, file.replaced);
                isDone.back() = restored && *restored;
                if (!restored)
                {
                    errors.push_back(restored.error().message);
                }
                continue;
            }
            osmium::Result<std::optional<project::Replaced>> replaced = project::changeFile(
                file.item.path, [&](std::string_view text) { return change(text, file.item.places); });
            if (!replaced)
            {
                errors.push_back(replaced.error().message);
            }
            else if (*replaced)
            {
                isDone.back() = true;
                file.replaced = std::move(**replaced);
            }
        }
        return [this, batch = std::move(batch), isDone = std::move(isDone), errors = std::move(errors)]() mutable {
            for (size_t i = 0; i < batch.size(); ++i)
            {
                if (isDone[i] && host.changedOnDisk)
                {
                    host.changedOnDisk(batch[i].item.path, editsOf(batch[i].replaced, outcome.isUndo));
                }
                count(std::move(batch[i]), isDone[i]);
            }
            for (const std::string& error : errors)
            {
                logError("{}", error);
            }
            if (outcome.failed == 0 && !errors.empty())
            {
                outcome.firstError = errors.front();
            }
            outcome.failed += errors.size();
            outcome.changed -= errors.size();
            next();
        };
    });
}

void FileChanges::finish()
{
    outcome.files = done.size();
    for (const Changed& file : done)
    {
        outcome.places += file.item.places.size();
    }
    files.clear();
    std::vector<Changed> finished = std::exchange(done, {});
    if (!outcome.isUndo)
    {
        undoable = std::move(finished);
    }
    running = false;
    host.done(outcome);
}

// --- Files that are open ----------------------------------------------------------

FileChanges::Result FileChanges::changeInEditor(Changed& changed)
{
    FileSession::File* file = openFileAt(session, changed.item.path);
    if (!file)
    {
        return Result::OnDisk;
    }
    file->buffer.endTrying(); // a name that's being typed
    std::optional<project::NewText> made = change(file->buffer.text().text(), changed.item.places);
    if (!made)
    {
        return Result::Changed;
    }
    std::vector<TextRange> references = file->references.all();
    TextState(file->buffer).replaceAll(changed.item.places, [&](size_t i) {
        const project::Replaced::Place& place = made->replaced.places[i];
        return made->text.substr(place.offset, place.newLength);
    });
    follow(*file, std::move(references), editsOf(made->replaced, false));
    changed.replaced = std::move(made->replaced);
    changed.file = file->number;
    changed.version = file->buffer.version();
    return Result::Done;
}

FileChanges::Result FileChanges::undoInEditor(const Changed& changed)
{
    FileSession::File* file = openFileAt(session, changed.item.path);
    if (file)
    {
        file->buffer.endTrying();
    }
    if (file && file->number == changed.file && file->buffer.version() == changed.version)
    {
        std::vector<TextRange> references = file->references.all();
        TextState(file->buffer).undo(); // the change is the latest edit
        follow(*file, std::move(references), editsOf(changed.replaced, true));
        return Result::Done;
    }
    // Without edits it's as it is on disk, and will be read again.
    return file && file->buffer.modified() ? Result::Changed : Result::OnDisk;
}

} // namespace osmium::editor
