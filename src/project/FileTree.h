#pragma once

// A folder's files as a tree (spec §10.6): what has been read of it, which
// folders are expanded, and which row is selected. Folders are read only
// when they're expanded, by the Project; here there's no file access except
// in readFolder().
//
// What's to be seen is a list of rows, one below the other, each a file or
// a folder somewhere in the tree.

#include "core/Error.h"
#include "project/Ignore.h"

#include <cstddef>
#include <filesystem>
#include <memory>
#include <span>
#include <vector>

namespace osmium::project {

// One thing in a folder.
struct Entry
{
    std::filesystem::path name;
    bool isFolder = false; // or a link to one
    bool isIgnored = false; // by git
};

struct Contents
{
    std::vector<Entry> entries;
    Ignores ignores; // that applied, for the folders in it
};

// What's in a folder, in the order it's shown: folders first, then files,
// each by name without regard to case. Without ".git". Slow (it's the disk),
// so it's for a worker.
Result<Contents> readFolder(const std::filesystem::path& folder, Ignores ignores = {});

class FileTree
{
public:
    struct Node
    {
        enum class State // of a folder
        {
            Unread,
            Reading,
            Read,
        };
        std::filesystem::path name;
        Node* parent = nullptr; // null for the root
        bool isFolder = false;
        bool isIgnored = false;
        bool expanded = false;
        State state = State::Unread;
        Ignores ignores; // in it, once it's read
        std::vector<std::unique_ptr<Node>> children;
    };
    struct Row
    {
        Node* node;
        size_t depth; // 0 for the root
    };

    // Only the root, not expanded.
    explicit FileTree(const std::filesystem::path& folder);

    const std::filesystem::path& folder() const
    {
        return root.name; // the root's is its whole path
    }
    std::filesystem::path pathOf(const Node& node) const;
    // The file or folder there, or null if it isn't known.
    Node* find(const std::filesystem::path& path);

    // --- The rows ---
    std::span<const Row> rows() const
    {
        return rowList;
    }
    size_t selected() const // a row
    {
        return selectedRow;
    }
    void select(size_t row);
    void moveSelection(long rows); // up (negative) or down, as far as it goes
    void selectParent();

    // Shows what's in a folder, if it has been read already. If not, it
    // has to be read now, and setContents() or readFailed() called: true
    // means that. False also if that's under way.
    bool expand(Node& node);
    void collapse(Node& node); // if the selected row was in it, it's selected
    void setContents(Node& node, const Contents& contents);
    void readFailed(Node& node); // it's collapsed; expanding it tries again

    // How far the view is scrolled down, in rows. Kept here, set by the view.
    double scroll = 0;

private:
    void updateRows();
    void addRows(Node& node, size_t depth);

    Node root;
    std::vector<Row> rowList;
    size_t selectedRow = 0;
};

} // namespace osmium::project
