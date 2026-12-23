#include "editor/SessionStore.h"

#include "core/File.h"
#include "core/Json.h"
#include "core/Log.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <string_view>
#include <system_error>
#include <utility>

namespace osmium::editor {

namespace {

std::optional<Json> readJson(const std::filesystem::path& path)
{
    std::error_code ignored;
    if (!std::filesystem::exists(path, ignored))
    {
        return std::nullopt;
    }
    Result<std::vector<std::byte>> bytes = readFile(path);
    Result<Json> json = bytes ? Json::parse({reinterpret_cast<const char*>(bytes->data()), bytes->size()})
                              : std::unexpected(bytes.error());
    if (!json)
    {
        logWarning("{}: {}", pathText(path), json.error().message);
        return std::nullopt;
    }
    return std::move(*json);
}

Result<void> writeText(const std::filesystem::path& path, const std::string& text)
{
    if (Result<void> created = createPrivateFolder(path.parent_path()); !created)
    {
        return created;
    }
    std::array<std::string_view, 1> pieces = {text};
    return writeFile(path, pieces);
}

} // namespace

Result<void> createPrivateFolder(const std::filesystem::path& path)
{
    std::error_code error;
    if (std::filesystem::is_directory(path, error))
    {
        return {};
    }
    std::filesystem::create_directories(path, error);
    if (!error)
    {
        std::filesystem::permissions(path, std::filesystem::perms::owner_all, error);
    }
    if (error)
    {
        return fail(ErrorCode::FileSystem, std::format("couldn't create {}: {}", pathText(path), error.message()));
    }
    return {};
}

SessionStore::SessionStore(std::filesystem::path folder) : stateFolder(std::move(folder))
{
}

std::filesystem::path SessionStore::folderFor(const std::filesystem::path& folder) const
{
    // The name is for people, and the hash tells folders with the same apart.
    std::string text = pathText(folder);
    uint64_t hash = 0xCBF29CE484222325; // FNV-1a: std::hash may be another one in the next version
    for (char c : text)
    {
        hash = (hash ^ static_cast<unsigned char>(c)) * 0x100000001B3;
    }
    std::string name;
    for (char c : pathText(folder.filename()).substr(0, 40))
    {
        bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
        name += plain ? c : '_';
    }
    return stateFolder / "folders" / std::format("{}-{:016x}", name, hash);
}

// --- Zoom -------------------------------------------------------------------------

Zoom SessionStore::zoom() const
{
    Zoom zoom;
    std::optional<Json> json = stateFolder.empty() ? std::nullopt : readJson(stateFolder / "zoom.json");
    auto read = [&](std::string_view name, int& percent) {
        const Json* value = json ? json->find(name) : nullptr;
        if (value && value->number() && *value->number() >= smallestZoom && *value->number() <= largestZoom)
        {
            percent = static_cast<int>(*value->number());
        }
    };
    read("everything", zoom.everything);
    read("text", zoom.text);
    return zoom;
}

void SessionStore::saveZoom(const Zoom& zoom)
{
    if (stateFolder.empty())
    {
        return;
    }
    Json json(Json::Object{{"everything", Json(static_cast<double>(zoom.everything))},
                           {"text", Json(static_cast<double>(zoom.text))}});
    if (Result<void> written = writeText(stateFolder / "zoom.json", json.write()); !written)
    {
        logWarning("{}", written.error().message);
    }
}

// --- Recent folders -------------------------------------------------------------------

std::vector<std::filesystem::path> SessionStore::recentFolders() const
{
    std::vector<std::filesystem::path> folders;
    std::optional<Json> json = stateFolder.empty() ? std::nullopt : readJson(stateFolder / "recent.json");
    if (const Json::Array* items = json ? json->array() : nullptr)
    {
        for (const Json& item : *items)
        {
            if (item.string() && !item.string()->empty())
            {
                folders.push_back(pathFromText(*item.string()));
            }
        }
    }
    return folders;
}

void SessionStore::opened(const std::filesystem::path& folder)
{
    std::vector<std::filesystem::path> folders = recentFolders();
    std::erase(folders, folder);
    folders.insert(folders.begin(), folder);
    while (folders.size() > mostFolders)
    {
        std::filesystem::path oldest = std::move(folders.back());
        folders.pop_back();
        if (Result<std::optional<FileLock>> free = lock(oldest); free && *free)
        {
            free->reset(); // on Windows it couldn't be deleted
            std::error_code ignored;
            std::filesystem::remove_all(folderFor(oldest), ignored);
        }
    }
    writeRecent(std::move(folders));
}

void SessionStore::forget(const std::filesystem::path& folder)
{
    std::vector<std::filesystem::path> folders = recentFolders();
    if (std::erase(folders, folder) > 0)
    {
        writeRecent(std::move(folders));
    }
}

void SessionStore::writeRecent(std::vector<std::filesystem::path> folders)
{
    if (stateFolder.empty())
    {
        return;
    }
    Json::Array items;
    for (const std::filesystem::path& folder : folders)
    {
        items.push_back(Json(pathText(folder)));
    }
    if (Result<void> written = writeText(stateFolder / "recent.json", Json(std::move(items)).write()); !written)
    {
        logWarning("{}", written.error().message);
    }
}

// --- A folder's session -----------------------------------------------------------------

Result<std::optional<FileLock>> SessionStore::lock(const std::filesystem::path& folder) const
{
    if (stateFolder.empty())
    {
        return fail(ErrorCode::FileSystem, "there's no home folder to remember anything in");
    }
    std::filesystem::path own = folderFor(folder);
    if (Result<void> created = createPrivateFolder(own); !created)
    {
        return std::unexpected(created.error());
    }
    return FileLock::take(own / "lock");
}

std::optional<SavedSession> SessionStore::load(const std::filesystem::path& folder) const
{
    std::optional<Json> json = stateFolder.empty() ? std::nullopt : readJson(folderFor(folder) / "session.json");
    if (!json)
    {
        return std::nullopt;
    }
    SavedSession session = readSession(*json);
    return !session.windows.empty() ? std::optional(std::move(session)) : std::nullopt;
}

std::function<void()> SessionStore::save(const std::filesystem::path& folder, const SavedSession& session)
{
    std::string text = stateFolder.empty() ? "" : toJson(session).write();
    if (stateFolder.empty() || (folder == lastFolder && text == lastText))
    {
        return {};
    }
    lastFolder = folder;
    lastText = text;
    return [done = writes, number = ++lastSave, path = folderFor(folder) / "session.json", text = std::move(text)] {
        std::lock_guard lock(done->mutex);
        if (number < done->last)
        {
            return;
        }
        done->last = number;
        if (Result<void> written = writeText(path, text); !written)
        {
            logWarning("{}", written.error().message);
        }
    };
}

} // namespace osmium::editor
