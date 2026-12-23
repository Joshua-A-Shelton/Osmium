#include "project/FileTree.h"

#include "core/File.h"

#include <algorithm>
#include <format>
#include <map>
#include <optional>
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

Result<Contents> readFolder(const std::filesystem::path& folder, Ignores ignores)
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
            bool isFolder = at->is_directory(unknown);
            bool isLink = at->is_symlink(unknown);
            bool isIgnored = ignores.contains(name, isFolder && !isLink);
            found.push_back({{std::move(name), isFolder, isIgnored, isLink}, lowerCase(text), text});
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
    Contents contents;
    contents.ignores = std::move(ignores);
    contents.entries.reserve(found.size());
    for (Found& each : found)
    {
        contents.entries.push_back(std::move(each.entry));
    }
    return contents;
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
        if (newNode && newNode->parent == &node)
        {
            rowList.push_back({newNode.get(), depth + 1});
        }
        for (const std::unique_ptr<Node>& child : node.children)
        {
            addRows(*child, depth + 1);
        }
    }
}

void FileTree::updateRows()
{
    setRows(rowList.empty() ? &root : rowList[selectedRow].node);
}

void FileTree::setRows(Node* selectedNode)
{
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
    if (!std::ranges::contains(rowList, namedNode, &Row::node))
    {
        namedNode = nullptr;
        newNode.reset();
    }
}

// --- Naming -----------------------------------------------------------------------

void FileTree::nameNew(Node& folder, bool isFolder)
{
    endNaming();
    newNode = std::make_unique<Node>();
    newNode->parent = &folder;
    newNode->isFolder = isFolder;
    namedNode = newNode.get();
    setRows(namedNode);
    reveal = true;
}

void FileTree::rename(Node& node)
{
    endNaming();
    namedNode = &node;
    setRows(namedNode);
    reveal = true;
}

void FileTree::endNaming()
{
    Node* selectedNode = rowList[selectedRow].node;
    if (isNamingNew())
    {
        selectedNode = selectedNode == namedNode ? namedNode->parent : selectedNode;
        newNode.reset();
    }
    namedNode = nullptr;
    setRows(selectedNode);
}

void FileTree::nameGiven(const std::filesystem::path& name)
{
    Node* node = namedNode;
    if (!node)
    {
        return;
    }
    if (isNamingNew())
    {
        std::vector<std::unique_ptr<Node>>& siblings = node->parent->children;
        auto known = std::ranges::find(siblings, name, [](const auto& c) -> const auto& { return c->name; });
        if (known != siblings.end()) // the folder has been read since
        {
            node = known->get();
            newNode.reset();
        }
        else
        {
            node->name = name;
            siblings.insert(siblings.begin(), std::move(newNode));
        }
    }
    else
    {
        node->name = name;
    }
    namedNode = nullptr;
    setRows(node);
    reveal = true;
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
    updateRows();
    return true;
}

void FileTree::collapse(Node& node)
{
    node.expanded = false;
    updateRows();
}

bool FileTree::setContents(Node& node, const Contents& contents)
{
    // The names and their order. (One just created or renamed here has yet to
    // go where it belongs.)
    bool changed = !node.isRead || !std::ranges::equal(node.children, contents.entries,
                                                       [](const auto& c, const Entry& e) { return c->name == e.name; });
    node.isRead = true;
    node.ignores = contents.ignores;

    // The ones that are still there are taken over, with all that's in them.
    std::map<std::filesystem::path, std::unique_ptr<Node>> before;
    for (std::unique_ptr<Node>& child : node.children)
    {
        std::filesystem::path name = child->name;
        before.emplace(std::move(name), std::move(child));
    }
    node.children.clear();
    node.children.reserve(contents.entries.size());
    for (const Entry& entry : contents.entries)
    {
        auto known = before.find(entry.name);
        if (known != before.end() && known->second->isFolder == entry.isFolder)
        {
            changed |= known->second->isIgnored != entry.isIgnored;
            node.children.push_back(std::move(known->second));
            before.erase(known);
        }
        else
        {
            changed = true;
            node.children.push_back(std::make_unique<Node>());
            node.children.back()->name = entry.name;
            node.children.back()->parent = &node;
            node.children.back()->isFolder = entry.isFolder;
        }
        node.children.back()->isIgnored = entry.isIgnored;
    }
    if (!changed)
    {
        return false;
    }

    // `before` has those that are gone. A row's own node, or the first one
    // around it that's gone too:
    auto goneAround = [&](Node* at) {
        Node* gone = nullptr;
        for (; at; at = at->parent)
        {
            auto found = before.find(at->name);
            gone = found != before.end() && found->second.get() == at ? at : gone;
        }
        return gone;
    };
    auto rowOf = [&](const Node* wanted) {
        return static_cast<size_t>(std::ranges::find(rowList, wanted, &Row::node) - rowList.begin());
    };
    Node* selectedNode = rowList[selectedRow].node;
    std::optional<size_t> goneRow;
    if (Node* gone = goneAround(selectedNode))
    {
        goneRow = rowOf(gone);
        selectedNode = &node;
    }
    // The first row in view stays there, unless that's the very top.
    size_t topRow = scroll >= 1 ? std::min(static_cast<size_t>(scroll), rowList.size() - 1) : 0;
    Node* topNode = goneAround(rowList[topRow].node) ? nullptr : rowList[topRow].node;

    setRows(selectedNode);
    if (goneRow)
    {
        select(*goneRow); // the one that took its place
    }
    if (topRow > 0 && topNode)
    {
        if (size_t row = rowOf(topNode); row < rowList.size())
        {
            scroll += static_cast<double>(row) - static_cast<double>(topRow);
        }
    }
    return true;
}

void FileTree::readFailed(Node& node)
{
    node.isRead = false;
    collapse(node);
}

} // namespace osmium::project
