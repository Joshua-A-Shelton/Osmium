#pragma once

// One thing a language server suggests to type (spec §8.1), as the completion
// list shows it and as it goes into the text.

#include "buffer/Rope.h"
#include "editor/Language.h"
#include "editor/TextDiff.h"
#include "lsp/Protocol.h"

#include <cstddef>
#include <string>
#include <vector>

namespace osmium::editor {

struct Suggestion
{
    // What's shown.
    std::string name;
    std::string parameters; // after the name: "(int by)"
    std::string type;       // what a function returns, say
    std::string header;     // that accepting it would include: "<vector>"
    std::string documentation;
    TextKind kind = TextKind::Plain;

    std::string filter; // what's typed is a part of this

    // What's inserted: `text`, with the cursor at `cursor` in it. The part from
    // `brackets` on are the brackets that a function or template gets.
    std::string text;
    size_t cursor = 0;
    size_t brackets = 0;
    std::vector<Replacement> others; // elsewhere in the file: an #include, say
};

// `text` is what the server had when it was asked.
Suggestion suggestionOf(lsp::CompletionItem item, const buffer::Rope& text, lsp::PositionEncoding encoding);

} // namespace osmium::editor
