#include "editor/UnsavedBackup.h"

#include "core/File.h"
#include "core/Json.h"
#include "core/Log.h"
#include "editor/SessionStore.h"

#include <algorithm>
#include <charconv>
#include <format>
#include <fstream>
#include <random>
#include <string_view>
#include <system_error>
#include <utility>

namespace osmium::editor {

namespace {

// After the last change; longer for large texts, as all of it is written.
constexpr std::chrono::milliseconds pause{1000};
constexpr size_t bytesPerSecond = 20'000'000;
// While typing goes on without one, a copy is made after so many pauses.
constexpr int mostPauses = 10;

std::string headerOf(const std::filesystem::path& file, const std::filesystem::path& project,
                     buffer::Encoding encoding, uint64_t diskHash)
{
    return Json(Json::Object{
                    {"file", Json(pathText(file))},
                    {"folder", Json(pathText(project))},
                    {"encoding", Json(buffer::encodingName(encoding))}, // to save it in: the copy is UTF-8
                    {"disk", Json(std::format("{:016x}", diskHash))}, // more digits than a number has here
                })
               .write(false) +
           "\n";
}

std::filesystem::path pathIn(const Json& header, std::string_view key)
{
    const Json* path = header.find(key);
    return path && path->string() ? pathFromText(*path->string()) : std::filesystem::path();
}

} // namespace

UnsavedBackup::UnsavedBackup(Host backupHost, std::filesystem::path allFolders)
    : host(std::move(backupHost)), folder(std::move(allFolders))
{
}

UnsavedBackup::~UnsavedBackup()
{
    if (!discard)
    {
        return;
    }
    for (Leftover& leftover : replaced)
    {
        remove(std::move(leftover));
    }
    if (ownLock)
    {
        std::error_code ignored;
        std::filesystem::remove_all(ownFolder, ignored);
        ownLock.reset(); // on Windows it couldn't be deleted
        std::filesystem::remove(std::filesystem::path(ownFolder) += ".lock", ignored);
    }
}

void UnsavedBackup::setProject(const std::filesystem::path& path)
{
    project = path;
}

bool UnsavedBackup::makeOwnFolder()
{
    if (ownLock)
    {
        return true;
    }
    std::random_device random;
    std::filesystem::path own = folder / std::format("{:08x}{:08x}", random(), random());
    Result<void> created = createPrivateFolder(folder);
    if (created)
    {
        // The lock first: a folder without one would be taken for a leftover.
        Result<std::optional<FileLock>> lock = FileLock::take(std::filesystem::path(own) += ".lock");
        if (lock && *lock)
        {
            created = createPrivateFolder(own);
            if (created)
            {
                ownFolder = own;
                ownLock = std::move(*lock);
                return true;
            }
        }
        else
        {
            created = lock ? fail(ErrorCode::FileSystem, "it's in use") : std::unexpected(lock.error());
        }
    }
    if (!std::exchange(hasFailed, true))
    {
        logError("{}", created.error().message);
        host.failed("Unsaved changes aren't backed up: " + created.error().message);
    }
    return false;
}

std::filesystem::path UnsavedBackup::copyOf(uint64_t file) const
{
    return ownFolder / std::format("{}.text", file);
}

// --- Keeping up -------------------------------------------------------------------------

void UnsavedBackup::update(std::span<const std::unique_ptr<FileSession::File>> files, Clock::time_point now)
{
    if (folder.empty())
    {
        return;
    }
    for (const std::unique_ptr<FileSession::File>& file : files)
    {
        const Buffer& buffer = file->buffer;
        if (!buffer.modified())
        {
            continue;
        }
        Entry& entry = entries[file->number];
        Version version = {buffer.versionToKeep(), file->onDisk.version, buffer.path(), project, buffer.encoding()};
        if (entry.wanted == version)
        {
            continue;
        }
        if (entry.wanted == entry.written) // it was up to date
        {
            entry.firstChange = now;
        }
        entry.wanted = std::move(version);
        entry.lastChange = now;
        entry.size = buffer.text().size();
    }
    std::erase_if(entries, [&](auto& item) {
        auto& [number, entry] = item;
        auto file = std::ranges::find_if(files, [&](const auto& f) { return f->number == number; });
        if (file != files.end() && (*file)->buffer.modified())
        {
            return false;
        }
        if (entry.wanted) // it's saved, or closed
        {
            entry.wanted.reset();
            entry.lastChange = now;
        }
        return !entry.written && !writing; // there's no copy, nor will there be
    });
}

UnsavedBackup::Clock::time_point UnsavedBackup::dueTime(const Entry& entry)
{
    if (!entry.wanted)
    {
        return entry.lastChange; // removing it can't wait: the text may have been thrown away
    }
    auto wait = pause + std::chrono::milliseconds(entry.size * 1000 / bytesPerSecond);
    return std::min(entry.lastChange + wait, entry.firstChange + mostPauses * wait);
}

std::optional<UnsavedBackup::Clock::time_point> UnsavedBackup::dueAt() const
{
    std::optional<Clock::time_point> due;
    for (const auto& [number, entry] : entries)
    {
        if (entry.wanted != entry.written)
        {
            Clock::time_point time = dueTime(entry);
            due = due ? std::min(*due, time) : time;
        }
    }
    if (!due && !replaced.empty() && !hasFailed) // or they're the only copies
    {
        due = Clock::time_point{}; // at once
    }
    return !writing ? due : std::nullopt;
}

void UnsavedBackup::writeDue(std::span<const std::unique_ptr<FileSession::File>> files, Clock::time_point now)
{
    if (writing)
    {
        return;
    }
    if (std::ranges::all_of(entries, [](const auto& item) { return item.second.wanted == item.second.written; }))
    {
        if (!hasFailed)
        {
            for (Leftover& leftover : std::exchange(replaced, {}))
            {
                remove(std::move(leftover));
            }
        }
        return;
    }
    struct Task
    {
        std::filesystem::path copy;
        std::optional<Version> version; // nothing: it's removed
        buffer::Rope text;
        buffer::Rope onDisk;
    };
    std::vector<Task> tasks;
    bool canWrite = std::ranges::any_of(entries, [](const auto& item) { return item.second.wanted.has_value(); })
                        ? makeOwnFolder()
                        : ownLock.has_value();
    for (auto& [number, entry] : entries)
    {
        if (entry.wanted == entry.written || dueTime(entry) > now)
        {
            continue;
        }
        entry.written = entry.wanted; // or if it fails: not again until the next change
        if (!canWrite)
        {
            continue;
        }
        Task& task = tasks.emplace_back(copyOf(number), entry.wanted);
        if (entry.wanted)
        {
            const FileSession::File& file =
                **std::ranges::find_if(files, [&](const auto& f) { return f->number == number; });
            task.text = file.buffer.textToKeep();
            task.onDisk = file.onDisk.text;
        }
    }
    std::erase_if(entries, [](const auto& item) { return !item.second.wanted && !item.second.written; });
    if (tasks.empty())
    {
        return;
    }
    writing = true;
    host.runInBackground([this, tasks = std::move(tasks)]() -> std::function<void()> {
        // On a worker: `this` is only passed along, not used.
        std::string problem;
        for (const Task& task : tasks)
        {
            if (!task.version)
            {
                std::error_code ignored;
                std::filesystem::remove(task.copy, ignored);
                continue;
            }
            std::string header = headerOf(task.version->path, task.version->project, task.version->encoding,
                                          hashOf(task.onDisk));
            std::vector<std::string_view> pieces = task.text.chunks(0, task.text.size());
            pieces.insert(pieces.begin(), header);
            if (Result<void> written = writeFile(task.copy, pieces); !written)
            {
                problem = written.error().message;
            }
        }
        return [this, problem] {
            writing = false;
            if (problem.empty())
            {
                hasFailed = false;
            }
            else if (!std::exchange(hasFailed, true))
            {
                logError("{}", problem);
                host.failed("Unsaved changes aren't backed up: " + problem);
            }
        };
    });
}

// --- What was left behind -----------------------------------------------------------------

std::vector<UnsavedBackup::Leftover> UnsavedBackup::findLeftovers(const std::filesystem::path& allFolders)
{
    std::vector<Leftover> found;
    std::error_code error;
    for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(allFolders, error))
    {
        std::error_code ignored;
        if (entry.path().extension() != ".lock")
        {
            continue;
        }
        Result<std::optional<FileLock>> lock = FileLock::take(entry.path());
        if (!lock || !*lock)
        {
            continue; // its Osmium is still running
        }
        std::filesystem::path own = std::filesystem::path(entry.path()).replace_extension();
        Leftover leftover = {.folder = own, .lockPath = entry.path(), .lock = std::move(**lock), .project = {}, .copies = {},
                             .written = std::filesystem::file_time_type::min()};
        for (const std::filesystem::directory_entry& copy : std::filesystem::directory_iterator(own, ignored))
        {
            if (copy.path().extension() != ".text") // writeFile's own, if it didn't get to the end
            {
                continue;
            }
            std::ifstream stream(copy.path(), std::ios::binary);
            std::string line;
            std::getline(stream, line);
            Result<Json> header = Json::parse(line);
            std::filesystem::path file = header ? pathIn(*header, "file") : std::filesystem::path();
            if (file.empty())
            {
                logWarning("{} isn't a copy of unsaved text", pathText(copy.path()));
                continue;
            }
            leftover.copies.push_back({copy.path(), file});
            leftover.written = std::max(leftover.written, std::filesystem::last_write_time(copy.path(), ignored));
            if (leftover.project.empty())
            {
                leftover.project = pathIn(*header, "folder");
            }
        }
        std::ranges::sort(leftover.copies, {}, &Copy::file);
        if (leftover.copies.empty())
        {
            remove(std::move(leftover));
            continue;
        }
        found.push_back(std::move(leftover));
    }
    return found;
}

std::vector<UnsavedBackup::Leftover> UnsavedBackup::ofProject(std::vector<Leftover> leftovers,
                                                              const std::filesystem::path& project)
{
    std::ranges::sort(leftovers, std::ranges::greater(), &Leftover::written);
    std::vector<Leftover> found;
    for (Leftover& leftover : leftovers)
    {
        bool hasOther = std::ranges::any_of(leftover.copies, [&](const Copy& copy) {
            return std::ranges::any_of(
                found, [&](const Leftover& other) { return std::ranges::contains(other.copies, copy.file, &Copy::file); });
        });
        if (leftover.project == project && !hasOther)
        {
            found.push_back(std::move(leftover));
        }
    }
    return found;
}

Result<FileSession::UnsavedText> UnsavedBackup::read(const std::filesystem::path& copy)
{
    Result<std::vector<std::byte>> bytes = readFile(copy);
    if (!bytes)
    {
        return std::unexpected(bytes.error());
    }
    std::string_view all(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    size_t end = all.find('\n');
    Result<Json> header = Json::parse(all.substr(0, end));
    if (end == std::string_view::npos || !header)
    {
        return fail(ErrorCode::InvalidData, std::format("{} isn't a copy of unsaved text", pathText(copy)));
    }
    FileSession::UnsavedText unsaved;
    unsaved.text = all.substr(end + 1);
    if (const Json* hash = header->find("disk"); hash && hash->string())
    {
        const std::string& digits = *hash->string();
        std::from_chars(digits.data(), digits.data() + digits.size(), unsaved.diskHash, 16);
    }
    if (const Json* encoding = header->find("encoding"); encoding && encoding->string())
    {
        unsaved.encoding = buffer::encodingNamed(*encoding->string());
    }
    return unsaved;
}

void UnsavedBackup::remove(Leftover leftover)
{
    std::error_code ignored;
    std::filesystem::remove_all(leftover.folder, ignored);
    {
        FileLock free = std::move(leftover.lock); // on Windows it couldn't be deleted
    }
    std::filesystem::remove(leftover.lockPath, ignored);
}

void UnsavedBackup::replaces(Leftover leftover)
{
    replaced.push_back(std::move(leftover));
}

} // namespace osmium::editor
