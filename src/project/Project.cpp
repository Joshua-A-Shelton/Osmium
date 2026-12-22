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
    host.runInBackground([this, path, findIgnores]() -> std::function<void()> {
        // On a worker: `this` is only passed along, not used.
        Result<Contents> contents = readFolder(path, findIgnores());
        return [this, path, contents = std::move(contents)] { folderRead(path, contents); };
    });
}

void Project::folderRead(const std::filesystem::path& path, const Result<Contents>& contents)
{
    // Another project may have been opened meanwhile.
    FileTree::Node* node = fileTree->find(path);
    if (!node || node->state != FileTree::Node::State::Reading)
    {
        return;
    }
    if (contents)
    {
        fileTree->setContents(*node, *contents);
    }
    else
    {
        fileTree->readFailed(*node);
        host.failed(contents.error().message);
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
