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
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace osmium::project {

// One thing in a folder.
struct Entry
{
    std::filesystem::path name;
    bool isFolder = false; // or a link to one
    bool isIgnored = false; // by git
    bool isLink = false;
};

struct Contents
{
    std::vector<Entry> entries;
    Ignores ignores; // that applied, for the folders in it
};

// For ordering names. Only A to Z: the rest of Unicode goes by its code.
std::string lowerCase(std::string text);

// What's in a folder, in the order it's shown: folders first, then files,
// each by name without regard to case. Without ".git". Slow (it's the disk),
// so it's for a worker.
Result<Contents> readFolder(const std::filesystem::path& folder, Ignores ignores = {});

class FileTree
{
public:
    struct Node
    {
        std::filesystem::path name;
        Node* parent = nullptr; // null for the root
        bool isFolder = false;
        bool isIgnored = false;
        bool expanded = false;
        // Of a folder: whether what's in it is known. It may have changed since,
        // if it isn't expanded.
        bool isRead = false;
        Ignores ignores; // in it, once it's read
        std::vector<std::unique_ptr<Node>> children;
        // The Project's: which of its jobs is reading it, or 0, and what has
        // changed since that began.
        uint64_t reading = 0;
        bool readAgain = false;
        bool rulesChanged = false;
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

    // Shows what's in a folder, as far as it's known. It has to be read then,
    // and setContents() or readFailed() called. False if it's a file, or
    // expanded already.
    bool expand(Node& node);
    void collapse(Node& node); // if the selected row was in it, it's selected
    // What's still there stays as it is: expanded, selected, and in its place
    // on the screen. False if there's nothing new to see.
    bool setContents(Node& node, const Contents& contents);
    void readFailed(Node& node); // it's collapsed; expanding it tries again

    // --- Naming ---
    // One row may be having its name typed: a file or folder that's there, or
    // a new one, which gets a row of its own just below its folder's. It's
    // selected meanwhile. It ends by itself if the row goes: if another
    // program deletes the file, say.
    void nameNew(Node& folder, bool isFolder); // the folder must be expanded
    void rename(Node& node);
    const Node* named() const // null if there's none
    {
        return namedNode;
    }
    bool isNamingNew() const
    {
        return namedNode && namedNode == newNode.get();
    }
    void endNaming(); // as it was before
    // It has this name now, on disk too. Its place among the others is
    // right once the folder has been read again.
    void nameGiven(const std::filesystem::path& name);

    // How far the view is scrolled down, in rows. Kept here, set by the view.
    double scroll = 0;
    // The view is to scroll to the selected row, and to clear this.
    bool reveal = false;

private:
    void updateRows();
    void setRows(Node* selectedNode);
    void addRows(Node& node, size_t depth);

    Node root;
    std::vector<Row> rowList;
    size_t selectedRow = 0;
    Node* namedNode = nullptr;
    std::unique_ptr<Node> newNode; // while it's being named; not among its parent's children
};

} // namespace osmium::project
