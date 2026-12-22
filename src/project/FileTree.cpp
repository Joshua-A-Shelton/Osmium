#include "project/FileTree.h"

#include "core/File.h"

#include <algorithm>
#include <format>
#include <string>
#include <system_error>
#include <utility>

namespace osmium::project {

namespace {

// For ordering names. Only A to Z: the rest of Unicode goes by its code.
std::string lowerCase(std::string text)
{
    for (char& c : text)
    {
        c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    }
    return text;
}

} // namespace

Result<std::vector<Entry>> readFolder(const std::filesystem::path& folder)
{
    struct Found
    {
        Entry entry;
        std::string key; // worked out once, rather than at each comparison
        std::string text;
    };
    std::vector<Found> found;
    std::error_code error;
    std::filesystem::directory_iterator at(folder, error);
    while (!error && at != std::filesystem::directory_iterator())
    {
        std::error_code unknown; // a broken link, say: shown as a file
        std::filesystem::path name = at->path().filename();
        if (name != ".git")
        {
            std::string text = pathText(name);
            found.push_back({{std::move(name), at->is_directory(unknown)}, lowerCase(text), text});
        }
        at.increment(error);
    }
    if (error)
    {
        return fail(ErrorCode::FileSystem, std::format("couldn't read {}: {}", pathText(folder), error.message()));
    }
    std::ranges::sort(found, [](const Found& a, const Found& b) {
        if (a.entry.isFolder != b.entry.isFolder)
        {
            return a.entry.isFolder;
        }
        return a.key != b.key ? a.key < b.key : a.text < b.text;
    });
    std::vector<Entry> entries;
    entries.reserve(found.size());
    for (Found& each : found)
    {
        entries.push_back(std::move(each.entry));
    }
    return entries;
}

FileTree::FileTree(const std::filesystem::path& folder)
{
    root.name = folder;
    root.isFolder = true;
    updateRows();
}

std::filesystem::path FileTree::pathOf(const Node& node) const
{
    return node.parent ? pathOf(*node.parent) / node.name : node.name;
}

FileTree::Node* FileTree::find(const std::filesystem::path& path)
{
    std::filesystem::path below = path.lexically_relative(root.name);
    if (below.empty())
    {
        return nullptr; // on another drive, for example
    }
    Node* node = &root;
    for (const std::filesystem::path& name : below)
    {
        if (name == ".")
        {
            continue; // the folder itself
        }
        auto child = std::ranges::find(node->children, name, [](const auto& c) -> const auto& { return c->name; });
        if (child == node->children.end())
        {
            return nullptr;
        }
        node = child->get();
    }
    return node;
}

// --- The rows ---------------------------------------------------------------------

void FileTree::addRows(Node& node, size_t depth)
{
    rowList.push_back({&node, depth});
    if (node.expanded)
    {
        for (const std::unique_ptr<Node>& child : node.children)
        {
            addRows(*child, depth + 1);
        }
    }
}

void FileTree::updateRows()
{
    Node* selectedNode = rowList.empty() ? &root : rowList[selectedRow].node;
    rowList.clear();
    addRows(root, 0);
    // It stays on the same file, or goes to the folder that was collapsed
    // around it.
    selectedRow = 0;
    for (; selectedNode; selectedNode = selectedNode->parent)
    {
        auto row = std::ranges::find(rowList, selectedNode, &Row::node);
        if (row != rowList.end())
        {
            selectedRow = static_cast<size_t>(row - rowList.begin());
            break;
        }
    }
}

void FileTree::select(size_t row)
{
    selectedRow = std::min(row, rowList.size() - 1);
}

void FileTree::moveSelection(long rows)
{
    long last = static_cast<long>(rowList.size()) - 1;
    selectedRow = static_cast<size_t>(std::clamp(static_cast<long>(selectedRow) + rows, 0L, last));
}

void FileTree::selectParent()
{
    if (const Node* parent = rowList[selectedRow].node->parent)
    {
        select(static_cast<size_t>(std::ranges::find(rowList, parent, &Row::node) - rowList.begin()));
    }
}

bool FileTree::expand(Node& node)
{
    if (!node.isFolder || node.expanded)
    {
        return false;
    }
    node.expanded = true;
    bool unread = node.contents == Node::Contents::Unread;
    if (unread)
    {
        node.contents = Node::Contents::Reading;
    }
    updateRows();
    return unread;
}

void FileTree::collapse(Node& node)
{
    node.expanded = false;
    updateRows();
}

void FileTree::setContents(Node& node, const std::vector<Entry>& entries)
{
    node.contents = Node::Contents::Read;
    node.children.clear();
    node.children.reserve(entries.size());
    for (const Entry& entry : entries)
    {
        node.children.push_back(std::make_unique<Node>());
        node.children.back()->name = entry.name;
        node.children.back()->parent = &node;
        node.children.back()->isFolder = entry.isFolder;
    }
    updateRows();
}

void FileTree::readFailed(Node& node)
{
    node.contents = Node::Contents::Unread;
    collapse(node);
}

} // namespace osmium::project
