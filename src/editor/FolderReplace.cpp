#include "editor/FolderReplace.h"

#include "core/File.h"
#include "core/Log.h"
#include "editor/TextState.h"

#include <algorithm>
#include <format>
#include <iterator>
#include <optional>
#include <string_view>
#include <utility>

namespace osmium::editor {

namespace {

// Files done by one job. Between two, saves have their turn.
constexpr size_t filesInJob = 32;

std::string counted(size_t count, std::string_view one, std::string_view several)
{
    return std::format("{} {}", count, count == 1 ? one : several);
}

} // namespace

FolderReplace::FolderReplace(Host replaceHost, FileSession& openFiles) : host(std::move(replaceHost)), session(openFiles)
{
}

void FolderReplace::replaceAll(const FolderSearch::Results& results, const std::string& replacement)
{
    if (running || results.found.empty())
    {
        return;
    }
    std::string with = replacement.empty() ? "nothing" : std::format("'{}'", replacement);
    if (!host.ask(std::format("Replace {} of '{}' in {} with {}?{}",
                              counted(results.matchCount, "match", "matches"), results.query.text,
                              counted(results.found.size(), "file", "files"), with,
                              results.isCut ? " There are more, which aren't listed." : "")))
    {
        return;
    }
    std::vector<Item> wanted;
    for (const project::FileMatches& file : results.found)
    {
        wanted.push_back({.path = results.pathOf(file), .matches = file.matches, .replaced = {}});
    }
    what = {results.query, replacement};
    begin(false, std::move(wanted));
}

void FolderReplace::undo()
{
    if (canUndo())
    {
        begin(true, std::exchange(undoable, {}));
    }
}

void FolderReplace::begin(bool undoing, std::vector<Item> wanted)
{
    running = true;
    isUndo = undoing;
    undoable.clear();
    items = std::move(wanted);
    position = 0;
    done.clear();
    changed = 0;
    failed = 0;
    firstError.clear();
    next();
}

// --- One file after another -------------------------------------------------------

void FolderReplace::count(Item&& item, bool isDone)
{
    if (isDone)
    {
        done.push_back(std::move(item));
    }
    else
    {
        ++changed;
    }
}

void FolderReplace::next()
{
    std::vector<Item> onDisk;
    while (position < items.size() && onDisk.size() < filesInJob)
    {
        // Only now, as files are opened and closed meanwhile.
        Item& item = items[position++];
        Outcome outcome = isUndo ? undoInEditor(item) : replaceInEditor(item);
        if (outcome == Outcome::OnDisk)
        {
            onDisk.push_back(std::move(item));
        }
        else
        {
            count(std::move(item), outcome == Outcome::Done);
        }
    }
    if (onDisk.empty())
    {
        finish();
        return;
    }
    if (items.size() > filesInJob)
    {
        session.showMessage(std::format("{}… {} of {} files", isUndo ? "Undoing" : "Replacing", position, items.size()));
    }
    session.changeOnDisk([this, isUndo = isUndo, what = what, batch = std::move(onDisk)]() mutable
                             -> std::function<void()> {
        // On a worker: `this` is only passed along, not used.
        std::vector<bool> isDone;
        std::vector<std::string> errors;
        for (Item& item : batch)
        {
            isDone.push_back(false);
            if (isUndo)
            {
                Result<bool> restored = project::restoreFile(item.path, what, item.replaced);
                isDone.back() = restored && *restored;
                if (!restored)
                {
                    errors.push_back(restored.error().message);
                }
                continue;
            }
            Result<std::optional<project::Replaced>> replaced = project::replaceInFile(item.path, what, item.matches);
            if (!replaced)
            {
                errors.push_back(replaced.error().message);
            }
            else if (*replaced)
            {
                isDone.back() = true;
                item.replaced = std::move(**replaced);
            }
        }
        return [this, batch = std::move(batch), isDone = std::move(isDone), errors = std::move(errors)]() mutable {
            for (size_t i = 0; i < batch.size(); ++i)
            {
                count(std::move(batch[i]), isDone[i]);
            }
            for (const std::string& error : errors)
            {
                logError("{}", error);
            }
            if (failed == 0 && !errors.empty())
            {
                firstError = errors.front();
            }
            failed += errors.size();
            changed -= errors.size();
            next();
        };
    });
}

void FolderReplace::finish()
{
    size_t matches = 0;
    for (const Item& item : done)
    {
        matches += item.matches.size();
    }
    std::string files = counted(done.size(), "file", "files");
    std::string message = isUndo ? std::format("Took back the replacement in {}", files)
                                 : std::format("Replaced {} in {}", matches, files);
    if (changed > 0)
    {
        message += std::format(". {} left alone, changed meanwhile", counted(changed, "file was", "files were"));
    }
    if (failed > 0)
    {
        message += std::format(". {} failed: {}", counted(failed, "file", "files"), firstError);
    }
    items.clear();
    std::vector<Item> finished = std::exchange(done, {});
    if (!isUndo)
    {
        undoable = std::move(finished);
    }
    running = false;
    host.done();
    session.showMessage(message, failed > 0);
}

// --- Files that are open ----------------------------------------------------------

FileSession::File* FolderReplace::openFile(const std::filesystem::path& path) const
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

FolderReplace::Outcome FolderReplace::replaceInEditor(Item& item)
{
    FileSession::File* file = openFile(item.path);
    if (!file)
    {
        return Outcome::OnDisk;
    }
    std::optional<project::NewText> changedText =
        project::replaceMatches(file->buffer.text().text(), what, item.matches);
    if (!changedText)
    {
        return Outcome::Changed;
    }
    std::vector<TextRange> ranges;
    for (uint64_t match : item.matches)
    {
        ranges.push_back({match, match + what.query.text.size()});
    }
    TextState(file->buffer).replaceAll(ranges, what.replacement);
    item.replaced = std::move(changedText->replaced);
    item.file = file->number;
    item.version = file->buffer.version();
    return Outcome::Done;
}

FolderReplace::Outcome FolderReplace::undoInEditor(const Item& item)
{
    FileSession::File* file = openFile(item.path);
    if (file && file->number == item.file && file->buffer.version() == item.version)
    {
        TextState(file->buffer).undo(); // the replacement is the latest edit
        return Outcome::Done;
    }
    // Without edits it's as it is on disk, and will be read again.
    return file && file->buffer.modified() ? Outcome::Changed : Outcome::OnDisk;
}

} // namespace osmium::editor
