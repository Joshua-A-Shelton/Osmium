#pragma once

// Text broken into lines that fit a width, for messages in boxes.

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace osmium::editor {

// Breaks at line breaks and between words, and within a word only if it
// doesn't fit a line of its own. Of what's more than `mostLines`, only an "…"
// is left.
std::vector<std::string> wrapped(std::string_view text, float width, size_t mostLines,
                                 const std::function<float(std::string_view)>& widthOf);

} // namespace osmium::editor
