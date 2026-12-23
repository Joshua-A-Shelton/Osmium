#include "project/Project.h"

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

void Project::open(const std::filesystem::path& folder)
{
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

} // namespace osmium::project
