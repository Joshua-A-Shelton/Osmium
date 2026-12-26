#pragma once

// What a language server knows about a name, taken apart for the message box
// (spec §8.1): how it's declared, and its comment.

#include <string>
#include <string_view>

namespace osmium::editor {

struct HoverText
{
    std::string declaration; // code
    std::string more;        // a constant's value, and its type if the declaration has "auto"
    std::string comment;

    bool isEmpty() const
    {
        return declaration.empty() && more.empty() && comment.empty();
    }
};

// From Markdown. What clangd says of a name besides, and the declaration does
// too (its parameters, say), is left out.
HoverText readHoverText(std::string_view markdown);

} // namespace osmium::editor
