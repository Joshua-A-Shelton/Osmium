#include "project/Project.h"

#include "core/File.h"
#include "project/Trash.h"

#include <algorithm>
#include <format>

#include <utility>

namespace osmium::project {

Project::Project(Host projectHost) : host(std::move(projectHost))
{
}

void Project::notify()
{
    ++currentVersion;
    host.changed();
}

void Project::open(const std::filesystem::path& folder, std::vector<std::filesystem::path> expanded)
{
    toExpand = std::move(expanded);
    stopNaming();
    fileTree = std::make_unique<FileTree>(folder);
    expand(*fileTree->rows().front().node);
    notify();
}

void Project::expand(FileTree::Node& node)
{
    if (fileTree->expand(node))
    {
        // Also if it's known: while it was collapsed, nobody watched it.
        host.watch();
        read(node, true);
    }
}

void Project::collapse(FileTree::Node& node)
{
    fileTree->collapse(node);
    host.watch();
}

std::vector<std::filesystem::path> Project::expandedFolders() const
{
    std::vector<std::filesystem::path> folders = foldersToWatch();
    if (fileTree)
    {
        std::erase(folders, fileTree->folder());
    }
    folders.insert(folders.end(), toExpand.begin(), toExpand.end()); // not read yet
    return folders;
}

std::vector<std::filesystem::path> Project::foldersToWatch() const
{
    std::vector<std::filesystem::path> folders;
    if (fileTree)
    {
        for (const FileTree::Row& row : fileTree->rows())
        {
            if (row.node->expanded)
            {
                folders.push_back(fileTree->pathOf(*row.node));
            }
        }
    }
    return folders;
}

void Project::foldersChanged(std::span<const FolderChange> changes)
{
    for (const FolderChange& change : changes)
    {
        FileTree::Node* node = fileTree ? fileTree->find(change.folder) : nullptr;
        if (node && node->expanded && (change.entries || change.rules))
        {
            read(*node, change.rules);
        }
    }
}

void Project::read(FileTree::Node& node, bool rulesChanged)
{
    node.rulesChanged |= rulesChanged;
    if (node.reading != 0)
    {
        node.readAgain = true;
        return;
    }
    node.reading = ++lastRead;
    std::filesystem::path path = fileTree->pathOf(node);
    // What's ignored in it follows from the folder it's in; for the topmost,
    // it has to be found out.
    std::function<Ignores()> findIgnores;
    if (const FileTree::Node* parent = node.parent)
    {
        findIgnores = [path, around = parent->ignores, isIgnored = node.isIgnored] {
            return around.inside(path, isIgnored);
        };
    }
    else
    {
        findIgnores = [path, userFile = host.userIgnoreFile] { return Ignores::of(path, userFile); };
    }
    host.runInBackground([this, path, findIgnores, number = node.reading]() -> std::function<void()> {
        // On a worker: `this` is only passed along, not used.
        Result<Contents> contents = readFolder(path, findIgnores());
        return [this, path, number, contents = std::move(contents)] { folderRead(path, number, contents); };
    });
}

void Project::folderRead(const std::filesystem::path& path, uint64_t number, const Result<Contents>& contents)
{
    // The folder may be gone meanwhile, or another project open.
    FileTree::Node* node = fileTree->find(path);
    if (!node || node->reading != number)
    {
        return;
    }
    node->reading = 0;
    bool readAgain = std::exchange(node->readAgain, false);
    bool rulesChanged = std::exchange(node->rulesChanged, false);
    if (path == revealIn)
    {
        revealIn.clear();
        fileTree->reveal = true; // its row may be another one now
    }
    if (!contents)
    {
        // One that was there before has been deleted: the folder it's in is
        // about to say so.
        bool isNews = !node->isRead || !node->parent;
        fileTree->readFailed(*node);
        host.watch();
        if (isNews)
        {
            host.failed(contents.error().message);
        }
        notify();
        return;
    }
    if (fileTree->setContents(*node, *contents))
    {
        notify();
    }
    for (size_t i = 0; i < node->children.size() && !toExpand.empty(); ++i)
    {
        FileTree::Node& child = *node->children[i];
        if (child.isFolder && std::erase(toExpand, path / child.name) > 0)
        {
            expand(child);
            notify();
        }
    }
    // Those that are gone.
    std::erase_if(toExpand, [&](const std::filesystem::path& folder) { return folder.parent_path() == path; });
    if (readAgain)
    {
        // It may be out of date already. Shown all the same, or a folder that
        // keeps changing would never be.
        read(*node, rulesChanged);
        return;
    }
    for (const std::unique_ptr<FileTree::Node>& child : node->children)
    {
        if (rulesChanged && child->expanded)
        {
            read(*child, true);
        }
    }
}

void Project::select(size_t row)
{
    fileTree->select(row);
    notify();
}

void Project::moveSelection(long rows)
{
    fileTree->moveSelection(rows);
    notify();
}

void Project::expandSelected()
{
    FileTree::Node& node = *fileTree->rows()[fileTree->selected()].node;
    if (node.expanded && !node.children.empty())
    {
        fileTree->moveSelection(1);
    }
    else
    {
        expand(node);
    }
    notify();
}

void Project::collapseSelected()
{
    FileTree::Node& node = *fileTree->rows()[fileTree->selected()].node;
    node.expanded ? collapse(node) : fileTree->selectParent();
    notify();
}

void Project::toggle(size_t row)
{
    FileTree::Node& node = *fileTree->rows()[row].node;
    node.expanded ? collapse(node) : expand(node);
    notify();
}

// --- Creating, renaming, deleting -----------------------------------------------

std::optional<std::string> nameProblem(std::string_view name, bool forWindows)
{
    if (name == "." || name == "..")
    {
        return std::format("'{}' stands for a folder already", name);
    }
    std::string_view forbidden = forWindows ? "/\\:*?\"<>|" : "/";
    if (size_t at = name.find_first_of(forbidden); at != std::string_view::npos)
    {
        return std::format("a name can't have '{}' in it", name[at]);
    }
    if (std::ranges::any_of(name, [](char c) { return c == 0 || (static_cast<unsigned char>(c) < 0x20); }))
    {
        return "a name can't have control characters in it";
    }
    if (forWindows)
    {
        // It would leave these out.
        if (name.ends_with(' ') || name.ends_with('.'))
        {
            return "on Windows, a name can't end with a space or a dot";
        }
        // These are devices, whatever the extension.
        std::string stem(name.substr(0, name.find('.')));
        stem.resize(stem.find_last_not_of(' ') + 1);
        std::ranges::transform(stem, stem.begin(),
                               [](char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c; });
        bool numbered = stem.size() == 4 && (stem.starts_with("COM") || stem.starts_with("LPT")) && stem[3] >= '1' &&
                        stem[3] <= '9';
        if (stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL" || numbered)
        {
            return std::format("'{}' is the name of a device on Windows", stem);
        }
    }
    return std::nullopt;
}

namespace {

void forgetReads(FileTree::Node& node)
{
    node.reading = 0;
    node.readAgain = false;
    for (const std::unique_ptr<FileTree::Node>& child : node.children)
    {
        forgetReads(*child);
    }
}

} // namespace

void Project::readAnew(const std::filesystem::path& folder)
{
    if (FileTree::Node* node = fileTree->find(folder))
    {
        forgetReads(*node);
        if (node->expanded)
        {
            read(*node, true);
        }
    }
}

void Project::nameNew(bool isFolder)
{
    stopNaming();
    FileTree::Node* folder = fileTree->rows()[fileTree->selected()].node;
    folder = folder->isFolder ? folder : folder->parent;
    expand(*folder);
    fileTree->nameNew(*folder, isFolder);
    notify();
}

void Project::renameSelected()
{
    stopNaming();
    FileTree::Node& node = *fileTree->rows()[fileTree->selected()].node;
    if (!node.parent)
    {
        host.failed("the opened folder can't be renamed here");
        return;
    }
    fileTree->rename(node);
    notify();
}

void Project::stopNaming()
{
    ++lastNaming;
    finishing = false;
    if (fileTree && fileTree->named())
    {
        fileTree->endNaming();
        notify();
    }
}

bool Project::isNewName(const std::string& name) const
{
    return !name.empty() && name != pathText(fileTree->named()->name);
}

void Project::finishNaming(const std::string& name)
{
    if (!fileTree->named() || finishing)
    {
        return;
    }
    if (!isNewName(name))
    {
        stopNaming();
        return;
    }
    if (std::optional<std::string> problem = nameProblem(name))
    {
        host.failed(*problem);
        return;
    }
    finishing = true;
    changeName(name, false);
}

void Project::leaveNaming(const std::string& name)
{
    // If it's finishing already, that goes on.
    if (fileTree && fileTree->named() && !finishing && isNewName(name))
    {
        changeName(name, true);
    }
    stopNaming();
}

void Project::changeName(const std::string& name, bool left)
{
    const FileTree::Node* node = fileTree->named();
    std::filesystem::path newName(std::u8string(name.begin(), name.end()));
    std::filesystem::path from = fileTree->isNamingNew() ? std::filesystem::path() : fileTree->pathOf(*node);
    std::filesystem::path to = fileTree->pathOf(*node->parent) / newName;
    bool opens = !left && from.empty() && !node->isFolder;
    host.changeOnDisk([this, name, from, to, opens, isFolder = node->isFolder,
                       number = lastNaming]() -> std::function<void()> {
        // On a worker: `this` is only passed along, not used.
        // After leaving, a name that can't be used is only found out here:
        // said at once, the click that left would clear the message.
        std::optional<std::string> problem = nameProblem(name);
        Result<void> done = problem         ? fail(ErrorCode::FileSystem, *problem)
                            : !from.empty() ? renamePath(from, to)
                            : isFolder      ? createFolder(to)
                                            : createFile(to);
        return [this, from, to, opens, number, done] {
            if (!done)
            {
                finishing = finishing && number != lastNaming;
                host.failed(done.error().message);
                return;
            }
            nameTaken(number, from, to);
            if (opens)
            {
                host.created(to);
            }
        };
    });
}

void Project::nameTaken(uint64_t number, const std::filesystem::path& from, const std::filesystem::path& to)
{
    if (number == lastNaming)
    {
        ++lastNaming;
        finishing = false;
        fileTree->nameGiven(to.filename());
        revealIn = to.parent_path();
    }
    // The user has gone on to something else meanwhile, so what's selected
    // stays. But it's still the same file or folder, expanded if it was.
    else if (FileTree::Node* node = from.empty() ? nullptr : fileTree->find(from))
    {
        node->name = to.filename();
    }
    host.watch();
    readAnew(to.parent_path());
    notify();
    if (!from.empty())
    {
        host.renamed(from, to);
    }
}

void Project::trashSelected()
{
    if (fileTree->isNamingNew())
    {
        stopNaming(); // it isn't there yet; the folder it was to be in stays
        return;
    }
    stopNaming();
    const FileTree::Node& node = *fileTree->rows()[fileTree->selected()].node;
    if (!node.parent)
    {
        host.failed("the opened folder can't be deleted here");
        return;
    }
    std::filesystem::path path = fileTree->pathOf(node);
    auto finished = [this, path](const Result<void>& done, bool forGood) {
        readAnew(path.parent_path()); // even if it failed: some of a folder may be gone
        done ? host.deleted(path, forGood) : host.failed(done.error().message);
    };
    host.changeOnDisk([this, path, finished]() -> std::function<void()> {
        Result<bool> moved = moveToTrash(path);
        return [this, path, finished, moved] {
            if (!moved || *moved)
            {
                finished(moved ? Result<void>() : std::unexpected(moved.error()), false);
            }
            else if (host.askDelete(path))
            {
                host.changeOnDisk([path, finished]() -> std::function<void()> {
                    Result<void> done = deletePath(path);
                    return [finished, done] { finished(done, true); };
                });
            }
        };
    });
}

} // namespace osmium::project
