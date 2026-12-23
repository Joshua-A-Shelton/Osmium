#include "editor/QuickOpen.h"

#include "core/File.h"

#include <algorithm>
#include <format>
#include <utility>

namespace osmium::editor {

namespace {

constexpr size_t mostRecent = 100;
constexpr size_t mostRows = 1000; // nobody scrolls further than that

} // namespace

// --- QuickOpen --------------------------------------------------------------------

QuickOpen::QuickOpen(Host quickOpenHost) : host(std::move(quickOpenHost))
{
}

QuickOpen::~QuickOpen()
{
    if (cancelListing)
    {
        *cancelListing = true;
    }
}

void QuickOpen::setFolder(const std::filesystem::path& path)
{
    if (cancelListing)
    {
        *std::exchange(cancelListing, nullptr) = true;
    }
    folder = path;
    files = nullptr;
}

void QuickOpen::wasInFront(const std::filesystem::path& file)
{
    std::erase(recent, file);
    recent.insert(recent.begin(), file);
    recent.resize(std::min(recent.size(), mostRecent));
}

void QuickOpen::renamed(const std::filesystem::path& from, const std::filesystem::path& to)
{
    for (std::filesystem::path& file : recent)
    {
        if (isWithin(file, from))
        {
            file = file == from ? to : to / file.lexically_relative(from);
        }
    }
}

std::shared_ptr<PickerList> QuickOpen::open(const std::filesystem::path& current)
{
    std::vector<std::string> listed;
    for (const std::filesystem::path& file : recent)
    {
        if (file != current)
        {
            listed.push_back(project::listedPath(file, folder));
        }
    }
    auto list = std::make_shared<QuickOpenList>(*this, std::move(listed));
    std::erase_if(lists, [](const std::weak_ptr<QuickOpenList>& old) { return old.expired(); });
    lists.push_back(list);
    if (!cancelListing && !folder.empty())
    {
        startListing();
    }
    list->search();
    return list;
}

std::filesystem::path QuickOpen::fileOf(const std::string& choice) const
{
    return folder / std::u8string(choice.begin(), choice.end()); // a whole path stays as it is
}

void QuickOpen::startListing()
{
    cancelListing = std::make_shared<std::atomic<bool>>(false);
    host.runInBackground([this, folder = folder, userFile = host.userIgnoreFile,
                          cancelled = cancelListing]() -> std::function<void()> {
        // On a worker: `this` is only passed along, not used.
        auto listed = std::make_shared<const project::FileList>(project::listFiles(folder, userFile, *cancelled));
        return [this, listed, cancelled] {
            if (*cancelled)
            {
                return; // another folder is open
            }
            cancelListing = nullptr;
            files = listed;
            if (files->isCut)
            {
                host.tell(std::format("Quick open has only the first {} files of this folder", files->size()));
            }
            for (const std::weak_ptr<QuickOpenList>& each : std::vector(lists))
            {
                if (std::shared_ptr<QuickOpenList> list = each.lock())
                {
                    list->search();
                }
            }
        };
    });
}

// --- QuickOpenList ----------------------------------------------------------------

QuickOpenList::QuickOpenList(QuickOpen& quickOpen, std::vector<std::string> recentFiles)
    : owner(quickOpen), recent(std::move(recentFiles))
{
}

std::string_view QuickOpenList::emptyText() const
{
    if (!owner.files && owner.cancelListing)
    {
        return "Listing the files…";
    }
    if (!hasShown)
    {
        return ""; // for a moment
    }
    if (!shownQuery.empty())
    {
        return "No matching file";
    }
    return owner.folder.empty() ? "No recent files. Ctrl+K Ctrl+O opens a folder" : "No files";
}

bool QuickOpenList::isReady() const
{
    // With an older list, there's no waiting for the new one.
    bool isListed = owner.files || !owner.cancelListing;
    return query == shownQuery && !searching && isListed;
}

void QuickOpenList::setQuery(std::string_view typed)
{
    query = typed;
    search();
}

void QuickOpenList::search()
{
    if (searching)
    {
        searchAgain = true;
        return;
    }
    searching = true;
    // The list may be gone by the time there's a result: the box was closed.
    owner.host.runInBackground([self = weak_from_this(), files = owner.files, folder = owner.folder, recent = recent,
                                query = query]() -> std::function<void()> {
        std::string wanted = query;
        if constexpr (std::filesystem::path::preferred_separator != '/')
        {
            std::ranges::replace(wanted, '\\', '/');
        }
        std::vector<project::FoundFile> found =
            project::findFiles(files ? *files : project::FileList(), folder, recent, wanted, mostRows);
        return [self, query, found = std::move(found)] {
            std::shared_ptr<QuickOpenList> list = self.lock();
            if (!list)
            {
                return;
            }
            list->searching = false;
            if (query == list->query)
            {
                list->show(found, query == list->shownQuery);
            }
            if (std::exchange(list->searchAgain, false))
            {
                list->search();
            }
            list->changed(); // last, as it may close the box
        };
    });
}

void QuickOpenList::show(std::span<const project::FoundFile> found, bool sameQuery)
{
    // If only the list of files is another one, the selected file stays so,
    // unless it was just the first.
    std::string before = sameQuery && !rows().empty() && selected() > 0 ? rows()[selected()].choice : "";
    std::vector<PickerRow> shown;
    shown.reserve(found.size());
    for (const project::FoundFile& file : found)
    {
        size_t slash = file.path.rfind('/');
        size_t name = slash == std::string::npos ? 0 : slash + 1;
        PickerRow row = {.choice = file.path, .title = file.path.substr(name), .detail = file.path.substr(0, name)};
        if (row.detail.size() > 1)
        {
            row.detail.pop_back(); // the last slash, unless it's all there is
        }
        for (size_t position : file.positions)
        {
            if (position >= name)
            {
                row.titleMatches.push_back(position - name);
            }
            else if (position < row.detail.size())
            {
                row.detailMatches.push_back(position);
            }
        }
        shown.push_back(std::move(row));
    }
    setRows(std::move(shown));
    shownQuery = query;
    hasShown = true;
    if (!before.empty())
    {
        select(static_cast<size_t>(std::ranges::find(rows(), before, &PickerRow::choice) - rows().begin()));
    }
}

} // namespace osmium::editor
