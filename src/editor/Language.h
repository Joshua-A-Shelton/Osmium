#pragma once

// A language, as a file describes it (spec §8.4): which files are in it, and
// how to tell the parts of its text apart, for coloring. Reading one is here;
// Lexer.h is what goes by it.
//
//   {
//       "files": ["*.toy"],
//       "states": {
//           "main": [
//               { "match": "/\\*", "color": "comment", "push": "comment" },
//               { "match": "\\d+", "color": "number" },
//               { "match": "[a-z]\\w*", "words": { "keyword": ["if", "for"] } }
//           ],
//           "comment": { "color": "comment", "end": "*/" }
//       }
//   }
//
// languageFileHelp has all there is to it, as users read it.

#include "core/Json.h"
#include "core/Regex.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace osmium::editor {

// What a piece of text is. A theme has a color for each.
enum class TextKind : uint8_t
{
    Plain,
    Comment,
    Keyword,
    Type,
    Function,
    String,
    Escape,
    Number,
    Directive,
};

struct LanguageRule
{
    Regex match;
    std::optional<TextKind> color; // else the state's
    struct Hash : std::hash<std::string_view>
    {
        using is_transparent = void;
    };
    std::unordered_map<std::string, TextKind, Hash, std::equal_to<>> words; // some matches are of another color
    std::vector<Regex> before;             // or if what follows matches one of these
    std::vector<TextKind> beforeColors;    // for each
    bool pop = false;                      // back to the state before this one
    std::optional<size_t> push;            // then into that one
    bool continues = false;                // at a line's end: the state goes on in the next
};

struct LanguageState
{
    TextKind color = TextKind::Plain; // of what no rule matches
    std::string end;                  // text that ends it; $1 is a group of the rule that led here
    bool endsWithLine = false;
    std::vector<std::shared_ptr<const LanguageRule>> rules; // the first that matches counts
};

struct Language
{
    std::string name;
    std::vector<std::string> files; // patterns for their names
    std::vector<LanguageState> states; // the first is "main"
};

// Reads a language file. Entries with a mistake are left out, and each gives a
// message that starts with its line.
std::vector<std::string> readLanguage(const Json& file, Language& language);

// Whether a name fits a pattern in which * is any text. Capitals don't matter.
bool fitsPattern(std::string_view name, std::string_view pattern);

// The languages Osmium comes with: their names, and files as above.
struct BuiltInLanguage
{
    std::string_view name;
    std::string_view file;
};
extern const std::vector<BuiltInLanguage> builtInLanguages;

// A comment that explains the format.
extern const std::string_view languageFileHelp;
// What the file for a new language starts out as.
std::string newLanguageFile(std::string_view pattern);

} // namespace osmium::editor
