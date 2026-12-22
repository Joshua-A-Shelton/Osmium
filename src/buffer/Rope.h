#pragma once

// The text buffer's storage (spec §7): a persistent B-tree rope.
//
// Text is held as UTF-8 in leaves of about 0.5-1 KB; internal nodes
// ("branches") have 8-16 children and record, for each child, how many
// bytes and newlines lie below it. That makes byte-offset and line lookups
// O(log n): a 1 GB file is about six levels deep.
//
// A Rope is a value: one pointer to its root node. Nodes never change
// once built. An edit returns a new Rope that copies only the nodes on the
// path to the change and shares everything else with the old one, which
// stays valid. So copying a Rope (a snapshot) is free, and other threads
// may read their copy while the main thread keeps editing (the node
// reference counts are atomic; spec §6.2).
//
// Offsets are byte offsets into the UTF-8 text. Lines end at '\n': a line
// of a CRLF file ends with "\r\n", and the text after the last '\n' is the
// last line (empty if the text ends with '\n').

#include "core/Ref.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace osmium::buffer {

namespace detail {
struct Node;
// Frees a node once nothing refers to it (called by Ref).
void destroyRefCounted(const Node* node);
} // namespace detail

class Rope
{
public:
    // Leaf sizes in bytes. A leaf can hold a little less than half the
    // maximum, so a cut can always move to the nearest character boundary.
    static constexpr size_t maxLeafBytes = 1024;
    static constexpr size_t minLeafBytes = 500;
    // Children per branch (the root may have fewer, but at least 2).
    static constexpr size_t maxChildren = 16;
    static constexpr size_t minChildren = 8;

    Rope(); // empty
    explicit Rope(std::string_view text);
    // Copying shares the nodes (a snapshot). Defined in Rope.cpp, where
    // nodes are a complete type that Ref can count.
    Rope(const Rope& other);
    Rope(Rope&& other) noexcept;
    Rope& operator=(const Rope& other);
    Rope& operator=(Rope&& other) noexcept;
    ~Rope();

    size_t size() const
    {
        return totalBytes;
    }
    bool empty() const
    {
        return totalBytes == 0;
    }
    // Newlines plus one: an empty text has one (empty) line.
    size_t lineCount() const
    {
        return totalNewlines + 1;
    }

    // The offset where `line` starts; size() for lines past the end.
    size_t lineStart(size_t line) const;
    // The offset of the '\n' that ends `line`, or size() for the last line.
    size_t lineEnd(size_t line) const;
    // The line that contains `offset` (offsets past the end count as the end).
    size_t lineOf(size_t offset) const;

    // Edits: each returns the edited text as a new Rope and leaves this one
    // unchanged. Offsets are clamped to the text; start > end is treated as
    // an empty range at start.
    [[nodiscard]] Rope replaced(size_t start, size_t end, std::string_view text) const;
    [[nodiscard]] Rope inserted(size_t offset, std::string_view text) const
    {
        return replaced(offset, offset, text);
    }
    [[nodiscard]] Rope erased(size_t start, size_t end) const
    {
        return replaced(start, end, {});
    }

    // Appends the bytes in [start, end) to `out`.
    void appendText(size_t start, size_t end, std::string& out) const;
    std::string text(size_t start, size_t end) const
    {
        std::string out;
        appendText(start, end, out);
        return out;
    }
    std::string text() const
    {
        return text(0, size());
    }
    // The bytes in [start, end) as the leaves hold them, in order, without
    // copying: for writing a file out. The views stay valid as long as this
    // Rope, or a copy of it, does.
    std::vector<std::string_view> chunks(size_t start, size_t end) const;

    // For tests and measurements.
    // Checks every structural rule; returns the first one broken, or "".
    std::string checkInvariants() const;
    // Levels from the root to the leaves (0 for an empty rope).
    size_t depth() const;
    struct MemoryUse
    {
        size_t leaves = 0;
        size_t branches = 0;
        size_t bytes = 0; // allocated for nodes (not counting the allocator's own overhead)
    };
    MemoryUse memoryUse() const;

private:
    Rope(Ref<const detail::Node> rootNode);

    Ref<const detail::Node> root; // null when empty
    size_t totalBytes = 0;
    size_t totalNewlines = 0;
};

} // namespace osmium::buffer
