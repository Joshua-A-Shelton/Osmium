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
    if (!fileTree->expand(node))
    {
        return;
    }
    host.runInBackground([this, path = fileTree->pathOf(node)]() -> std::function<void()> {
        // On a worker: `this` is only passed along, not used.
        Result<std::vector<Entry>> entries = readFolder(path);
        return [this, path, entries = std::move(entries)] { folderRead(path, entries); };
    });
}

void Project::folderRead(const std::filesystem::path& path, const Result<std::vector<Entry>>& entries)
{
    // Another project may have been opened meanwhile.
    FileTree::Node* node = fileTree->find(path);
    if (!node || node->contents != FileTree::Node::Contents::Reading)
    {
        return;
    }
    if (entries)
    {
        fileTree->setContents(*node, *entries);
    }
    else
    {
        fileTree->readFailed(*node);
        host.failed(entries.error().message);
    }
    notify();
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
    node.expanded ? fileTree->collapse(node) : fileTree->selectParent();
    notify();
}

void Project::toggle(size_t row)
{
    FileTree::Node& node = *fileTree->rows()[row].node;
    node.expanded ? fileTree->collapse(node) : expand(node);
    notify();
}

} // namespace osmium::project
