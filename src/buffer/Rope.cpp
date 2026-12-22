#include "buffer/Rope.h"

#include <algorithm>
#include <cstring>
#include <format>
#include <new>
#include <vector>

namespace osmium::buffer {

namespace detail {

// What a parent records about each child.
struct Summary
{
    uint64_t bytes = 0;
    uint64_t newlines = 0;
};

struct Node : RefCounted
{
    uint8_t height = 0; // 0: a Leaf; otherwise a Branch, one above its children
};

// A leaf's text is stored right after the Leaf itself, in the same
// allocation, sized to fit exactly: leaves never change, so they never grow.
struct Leaf : Node
{
    uint32_t length = 0;
    uint32_t newlines = 0;

    std::string_view text() const
    {
        return {reinterpret_cast<const char*>(this + 1), length};
    }
};

struct Branch : Node
{
    uint32_t count = 0;
    Summary summaries[Rope::maxChildren];
    Ref<const Node> children[Rope::maxChildren];
};

void destroyRefCounted(const Node* node)
{
    if (node->height == 0)
    {
        const Leaf* leaf = static_cast<const Leaf*>(node);
        size_t bytes = sizeof(Leaf) + leaf->length;
        leaf->~Leaf();
        ::operator delete(const_cast<Leaf*>(leaf), bytes);
    }
    else
    {
        // Releases the children, which may free them in turn.
        delete static_cast<const Branch*>(node);
    }
}

} // namespace detail

namespace {

using detail::Branch;
using detail::Leaf;
using detail::Node;
using detail::Summary;
using NodeRef = Ref<const Node>;
using Nodes = std::vector<NodeRef>;

const Leaf& asLeaf(const Node& node)
{
    return static_cast<const Leaf&>(node);
}
const Branch& asBranch(const Node& node)
{
    return static_cast<const Branch&>(node);
}

Summary summarize(const Node& node)
{
    if (node.height == 0)
    {
        return {asLeaf(node).length, asLeaf(node).newlines};
    }
    Summary total;
    const Branch& branch = asBranch(node);
    for (uint32_t i = 0; i < branch.count; ++i)
    {
        total.bytes += branch.summaries[i].bytes;
        total.newlines += branch.summaries[i].newlines;
    }
    return total;
}

bool underfull(const Node& node)
{
    return node.height == 0 ? asLeaf(node).length < Rope::minLeafBytes : asBranch(node).count < Rope::minChildren;
}

NodeRef makeLeaf(std::string_view text)
{
    void* memory = ::operator new(sizeof(Leaf) + text.size());
    Leaf* leaf = new (memory) Leaf();
    leaf->length = static_cast<uint32_t>(text.size());
    leaf->newlines = static_cast<uint32_t>(std::count(text.begin(), text.end(), '\n'));
    std::memcpy(reinterpret_cast<char*>(leaf + 1), text.data(), text.size());
    return NodeRef(leaf);
}

// May a leaf end just before text[i]? Not inside a UTF-8 sequence (before
// a continuation byte, 10xxxxxx), and not between the '\r' and '\n' of a
// CRLF, so a leaf always holds whole characters and whole line breaks.
bool isBoundary(std::string_view text, size_t i)
{
    if (i == 0 || i >= text.size())
    {
        return true;
    }
    bool continuation = (static_cast<uint8_t>(text[i]) & 0xC0) == 0x80;
    bool insideCrlf = text[i - 1] == '\r' && text[i] == '\n';
    return !continuation && !insideCrlf;
}

// The boundary nearest `target` (a UTF-8 sequence is at most 4 bytes, so
// one is never more than 3 away in valid text). Invalid text (say, a run
// of stray continuation bytes) may have none nearby; then `target` it is.
size_t nearestBoundary(std::string_view text, size_t target)
{
    for (size_t distance = 0; distance <= 3; ++distance)
    {
        if (target >= distance && isBoundary(text, target - distance))
        {
            return target - distance;
        }
        if (target + distance <= text.size() && isBoundary(text, target + distance))
        {
            return target + distance;
        }
    }
    return target;
}

// Cuts text into leaves of nearly equal size, each at most maxLeafBytes
// and (when there are two or more) at least minLeafBytes. Pieces aim for 4
// bytes under the maximum, so moving a cut to a boundary can't overflow.
Nodes makeLeaves(std::string_view text)
{
    Nodes leaves;
    if (text.empty())
    {
        return leaves;
    }
    constexpr size_t target = Rope::maxLeafBytes - 4;
    size_t count = (text.size() + target - 1) / target;
    leaves.reserve(count);
    size_t start = 0;
    for (size_t i = 1; i <= count; ++i)
    {
        size_t end = i == count ? text.size() : nearestBoundary(text, text.size() * i / count);
        leaves.push_back(makeLeaf(text.substr(start, end - start)));
        start = end;
    }
    return leaves;
}

NodeRef makeBranch(const NodeRef* children, size_t count)
{
    Branch* branch = new Branch();
    branch->height = static_cast<uint8_t>(children[0]->height + 1);
    branch->count = static_cast<uint32_t>(count);
    for (size_t i = 0; i < count; ++i)
    {
        branch->children[i] = children[i];
        branch->summaries[i] = summarize(*children[i]);
    }
    return NodeRef(branch);
}

// Groups same-height nodes under as few branches as possible, spreading
// them evenly: 17 nodes become branches of 8 and 9, never 16 and 1.
Nodes group(const Nodes& nodes)
{
    Nodes branches;
    if (nodes.empty())
    {
        return branches;
    }
    size_t count = (nodes.size() + Rope::maxChildren - 1) / Rope::maxChildren;
    size_t start = 0;
    for (size_t i = 1; i <= count; ++i)
    {
        size_t end = nodes.size() * i / count;
        branches.push_back(makeBranch(&nodes[start], end - start));
        start = end;
    }
    return branches;
}

Nodes mergePair(const Node& a, const Node& b);

// Nodes in list[first, last) may be underfull (too few bytes or children):
// merge each such node with a neighbor until none is, or only one node is
// left (the parent above deals with that one).
void fixUnderfull(Nodes& list, size_t first, size_t last)
{
    size_t i = first;
    while (i < last && i < list.size() && list.size() > 1)
    {
        if (!underfull(*list[i]))
        {
            ++i;
            continue;
        }
        // With the next node if there is one, else the previous.
        size_t a = i + 1 < list.size() ? i : i - 1;
        Nodes merged = mergePair(*list[a], *list[a + 1]);
        list.erase(list.begin() + static_cast<ptrdiff_t>(a), list.begin() + static_cast<ptrdiff_t>(a + 2));
        list.insert(list.begin() + static_cast<ptrdiff_t>(a), merged.begin(), merged.end());
        // The region now covers the merged nodes too; look again from a.
        last = std::max(last, a + 2) - 2 + merged.size();
        i = a;
    }
}

// Two neighboring nodes of the same height as one or two nodes, neither
// underfull unless their contents together are too small for one.
Nodes mergePair(const Node& a, const Node& b)
{
    if (a.height == 0)
    {
        std::string text;
        text.reserve(asLeaf(a).length + asLeaf(b).length);
        text.append(asLeaf(a).text());
        text.append(asLeaf(b).text());
        return makeLeaves(text);
    }
    const Branch& left = asBranch(a);
    const Branch& right = asBranch(b);
    Nodes children(left.children, left.children + left.count);
    children.insert(children.end(), right.children, right.children + right.count);
    // Where they meet, a's last child and b's first may both be underfull
    // (that's how a and b became small): fix those first.
    fixUnderfull(children, left.count - 1, left.count + 1);
    return group(children);
}

// Replaces bytes [start, end) of `node` with `text`. Returns the result as
// nodes of the node's height: none if it's all gone, more than one if it
// grew. When several nodes are returned, they and everything below them
// meet the size rules. A lone returned node may be underfull, and so may
// a chain of lone children below it (a branch left with one child can't
// fix that child: it has no siblings). The parent fixes both, merging the
// node with a neighbor; mergePair then repairs the chain at the seam.
Nodes edit(const Node& node, uint64_t start, uint64_t end, std::string_view text)
{
    if (node.height == 0)
    {
        std::string_view old = asLeaf(node).text();
        std::string combined;
        combined.reserve(old.size() - (end - start) + text.size());
        combined.append(old.substr(0, start));
        combined.append(text);
        combined.append(old.substr(end));
        return makeLeaves(combined);
    }

    const Branch& branch = asBranch(node);
    // The children where the range starts and ends. A position on the
    // border between two children belongs to the left one.
    uint32_t first = 0;
    uint64_t firstOffset = 0;
    while (first + 1 < branch.count && start > firstOffset + branch.summaries[first].bytes)
    {
        firstOffset += branch.summaries[first].bytes;
        ++first;
    }
    uint32_t last = first;
    uint64_t lastOffset = firstOffset;
    while (last + 1 < branch.count && end > lastOffset + branch.summaries[last].bytes)
    {
        lastOffset += branch.summaries[last].bytes;
        ++last;
    }

    Nodes replaced;
    if (first == last)
    {
        replaced = edit(*branch.children[first], start - firstOffset, end - firstOffset, text);
    }
    else
    {
        // The new text goes into the first child; the children wholly
        // inside the range are dropped; the last child loses its start.
        replaced = edit(*branch.children[first], start - firstOffset, branch.summaries[first].bytes, text);
        Nodes tail = edit(*branch.children[last], 0, end - lastOffset, {});
        replaced.insert(replaced.end(), tail.begin(), tail.end());
    }

    Nodes children(branch.children, branch.children + first);
    children.insert(children.end(), replaced.begin(), replaced.end());
    children.insert(children.end(), branch.children + last + 1, branch.children + branch.count);
    fixUnderfull(children, first, first + replaced.size());
    return group(children);
}

void appendRange(const Node& node, uint64_t start, uint64_t end, std::string& out)
{
    if (node.height == 0)
    {
        out.append(asLeaf(node).text().substr(start, end - start));
        return;
    }
    const Branch& branch = asBranch(node);
    uint64_t offset = 0;
    for (uint32_t i = 0; i < branch.count && offset < end; ++i)
    {
        uint64_t bytes = branch.summaries[i].bytes;
        if (offset + bytes > start)
        {
            appendRange(*branch.children[i], std::max(start, offset) - offset, std::min(end, offset + bytes) - offset,
                        out);
        }
        offset += bytes;
    }
}

void collectChunks(const Node& node, uint64_t start, uint64_t end, std::vector<std::string_view>& out)
{
    if (node.height == 0)
    {
        out.push_back(asLeaf(node).text().substr(start, end - start));
        return;
    }
    const Branch& branch = asBranch(node);
    uint64_t offset = 0;
    for (uint32_t i = 0; i < branch.count && offset < end; ++i)
    {
        uint64_t bytes = branch.summaries[i].bytes;
        if (offset + bytes > start)
        {
            collectChunks(*branch.children[i], std::max(start, offset) - offset, std::min(end, offset + bytes) - offset,
                          out);
        }
        offset += bytes;
    }
}

std::string check(const Node& node, bool isRoot, size_t leafHeight)
{
    if (node.height == 0)
    {
        const Leaf& leaf = asLeaf(node);
        std::string_view text = leaf.text();
        if (leaf.length > Rope::maxLeafBytes)
        {
            return std::format("leaf of {} bytes", leaf.length);
        }
        if (!isRoot && leaf.length < Rope::minLeafBytes)
        {
            return std::format("underfull leaf of {} bytes", leaf.length);
        }
        if (leaf.length == 0)
        {
            return "empty leaf";
        }
        if (leaf.newlines != static_cast<size_t>(std::count(text.begin(), text.end(), '\n')))
        {
            return "leaf newline count is wrong";
        }
        return leafHeight == 0 ? "" : "leaves at different depths";
    }
    const Branch& branch = asBranch(node);
    if (branch.count > Rope::maxChildren || branch.count < (isRoot ? 2u : Rope::minChildren))
    {
        return std::format("branch with {} children", branch.count);
    }
    for (uint32_t i = 0; i < branch.count; ++i)
    {
        const Node& child = *branch.children[i];
        if (child.height + 1 != node.height)
        {
            return "child at the wrong height";
        }
        Summary actual = summarize(child);
        if (actual.bytes != branch.summaries[i].bytes || actual.newlines != branch.summaries[i].newlines)
        {
            return "summary doesn't match its child";
        }
        if (std::string problem = check(child, false, leafHeight - 1); !problem.empty())
        {
            return problem;
        }
    }
    return "";
}

void countMemory(const Node& node, Rope::MemoryUse& use)
{
    if (node.height == 0)
    {
        ++use.leaves;
        use.bytes += sizeof(Leaf) + asLeaf(node).length;
        return;
    }
    ++use.branches;
    use.bytes += sizeof(Branch);
    const Branch& branch = asBranch(node);
    for (uint32_t i = 0; i < branch.count; ++i)
    {
        countMemory(*branch.children[i], use);
    }
}

} // namespace

Rope::Rope(std::string_view text) : Rope(Rope().replaced(0, 0, text))
{
}

Rope::Rope() = default;
Rope::Rope(const Rope& other) = default;
Rope::Rope(Rope&& other) noexcept = default;
Rope& Rope::operator=(const Rope& other) = default;
Rope& Rope::operator=(Rope&& other) noexcept = default;
Rope::~Rope() = default;

Rope::Rope(Ref<const detail::Node> rootNode) : root(std::move(rootNode))
{
    if (root)
    {
        Summary total = summarize(*root);
        totalBytes = total.bytes;
        totalNewlines = total.newlines;
    }
}

Rope Rope::replaced(size_t start, size_t end, std::string_view text) const
{
    start = std::min(start, size());
    end = std::clamp(end, start, size());
    if (start == end && text.empty())
    {
        return *this;
    }
    Nodes result = root ? edit(*root, start, end, text) : makeLeaves(text);
    // Stack branches until one root is left.
    while (result.size() > 1)
    {
        result = group(result);
    }
    NodeRef newRoot = result.empty() ? NodeRef() : result[0];
    // A root with one child is a level too many.
    while (newRoot && newRoot->height > 0 && asBranch(*newRoot).count == 1)
    {
        newRoot = asBranch(*newRoot).children[0];
    }
    return Rope(std::move(newRoot));
}

size_t Rope::lineStart(size_t line) const
{
    if (line == 0)
    {
        return 0;
    }
    if (line > totalNewlines)
    {
        return size();
    }
    // Find the line-th newline; the line starts just after it.
    uint64_t remaining = line;
    uint64_t offset = 0;
    const Node* node = root.get();
    while (node->height > 0)
    {
        const Branch& branch = asBranch(*node);
        uint32_t i = 0;
        while (branch.summaries[i].newlines < remaining)
        {
            remaining -= branch.summaries[i].newlines;
            offset += branch.summaries[i].bytes;
            ++i;
        }
        node = branch.children[i].get();
    }
    std::string_view text = asLeaf(*node).text();
    // find() looks at many bytes at a time; this runs several times for
    // each line on screen, every frame.
    size_t position = text.find('\n');
    while (--remaining > 0)
    {
        position = text.find('\n', position + 1);
    }
    return offset + position + 1;
}

size_t Rope::lineEnd(size_t line) const
{
    return line + 1 < lineCount() ? lineStart(line + 1) - 1 : size();
}

size_t Rope::lineOf(size_t offset) const
{
    if (!root)
    {
        return 0;
    }
    offset = std::min(offset, size());
    uint64_t newlines = 0;
    uint64_t remaining = offset;
    const Node* node = root.get();
    while (node->height > 0)
    {
        const Branch& branch = asBranch(*node);
        uint32_t i = 0;
        // Skip whole children before the offset (the end of the text
        // belongs to the last child).
        while (i + 1 < branch.count && remaining >= branch.summaries[i].bytes)
        {
            remaining -= branch.summaries[i].bytes;
            newlines += branch.summaries[i].newlines;
            ++i;
        }
        node = branch.children[i].get();
    }
    std::string_view text = asLeaf(*node).text().substr(0, remaining);
    return newlines + std::count(text.begin(), text.end(), '\n');
}

void Rope::appendText(size_t start, size_t end, std::string& out) const
{
    end = std::min(end, size());
    if (root && start < end)
    {
        // No reserve: an exact one would defeat append's doubling, making
        // many small appends to one string quadratic.
        appendRange(*root, start, end, out);
    }
}

std::vector<std::string_view> Rope::chunks(size_t start, size_t end) const
{
    std::vector<std::string_view> out;
    end = std::min(end, size());
    if (root && start < end)
    {
        collectChunks(*root, start, end, out);
    }
    return out;
}

std::string Rope::checkInvariants() const
{
    if (!root)
    {
        return totalBytes == 0 && totalNewlines == 0 ? "" : "empty rope with a size";
    }
    Summary total = summarize(*root);
    if (total.bytes != totalBytes || total.newlines != totalNewlines)
    {
        return "rope totals don't match the root";
    }
    return check(*root, true, root->height);
}

size_t Rope::depth() const
{
    return root ? root->height + 1u : 0u;
}

Rope::MemoryUse Rope::memoryUse() const
{
    MemoryUse use;
    if (root)
    {
        countMemory(*root, use);
    }
    return use;
}

} // namespace osmium::buffer
