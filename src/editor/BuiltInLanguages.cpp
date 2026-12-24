// The languages Osmium comes with, as the files they could be (Language.h).
// Osmium's language.edit command copies one to the user's folder, so they're
// written to be read.

#include "editor/Language.h"

#include <format>

namespace osmium::editor {

const std::string_view languageFileHelp = R"json(// A language: how its text is colored and edited. It applies as soon as this file is
// saved. The file's name is the language's; with the name of one that Osmium
// comes with, it's used instead of that.
//
// "files" has patterns for the names of its files, where * is any text.
//
// "comment" has what starts a comment that ends with the line, and what starts
// and ends any other. One of the two is enough for switching comments on and
// off. "pairs" are the characters that belong together: brackets, for
// indenting and for marking the other one, and quotes, which are only closed.
//
// "server" is the language server: a program that finds errors, and its
// arguments. It has to be installed. null is for none.
//
// "states" says what's what. The text is always in one of them, first in
// "main". A state is a list of rules, and the first one that matches where the
// text goes on counts. What none matches has the state's own color. A rule has:
//
//   "match"      a regular expression. It sees one line at a time.
//   "color"      text, comment, keyword, type, function, string, escape,
//                number or directive. Without it, it's the state's color.
//   "words"      other colors for some of the words it matches.
//   "before"     other colors if what follows matches something.
//   "push"       from here on, the text is in another state,
//   "pop"        or again in the one before (true).
//   "continues"  if it's the last thing in a line, the state goes on in the
//                next, even if it "endsWithLine" (true).
//   "include"    instead of all that: the rules of another state.
//
// A state may also be written as { }, with its "rules" and:
//
//   "color"         of what no rule matches.
//   "end"           text that ends the state. $1 in it is what the first group
//                   in ( ) matched, in the rule that led here.
//   "endsWithLine"  the state doesn't go on in the next line (true).
//
// Colors are the theme's. In JSON, a \ is written \\.
)json";

namespace {

constexpr std::string_view cpp = R"json({
    "files": ["*.cpp", "*.cc", "*.cxx", "*.c++", "*.c", "*.h", "*.hh", "*.hpp", "*.hxx", "*.h++", "*.inl", "*.ipp",
              "*.tpp", "*.ixx", "*.cppm", "*.ino"],
    "comment": { "line": "//", "block": ["/*", "*/"] },
    "pairs": ["()", "[]", "{}", "\"\"", "''"],
    "server": { "command": "clangd", "args": ["--background-index", "--background-index-priority=low"] },

    "states": {
        "main": [
            { "match": "^\\s*#\\s*(include|include_next|import|embed)\\b", "color": "directive", "push": "include" },
            { "match": "^\\s*#\\s*\\w*", "color": "directive", "push": "directive" },
            { "include": "code" }
        ],
        "code": [
            { "match": "//", "color": "comment", "push": "lineComment" },
            { "match": "/\\*", "color": "comment", "push": "blockComment" },
            { "match": "(?:u8|[uUL])?R\"([^()\\\\\\s]{0,16})\\(", "color": "string", "push": "rawString" },
            { "match": "(?:u8|[uUL])?\"", "color": "string", "push": "string" },
            { "match": "(?:u8|[uUL])?'", "color": "string", "push": "character" },
            { "match": "\\.?\\d(?:[eEpP][+-]|'?[\\w.])*", "color": "number" },
            {
                "match": "[^\\W\\d]\\w*",
                "words": {
                    "keyword": [
                        "alignas", "alignof", "and", "and_eq", "asm", "bitand", "bitor", "break", "case", "catch",
                        "class", "co_await", "co_return", "co_yield", "compl", "concept", "const", "const_cast",
                        "consteval", "constexpr", "constinit", "continue", "decltype", "default", "delete", "do",
                        "dynamic_cast", "else", "enum", "explicit", "export", "extern", "false", "final", "for",
                        "friend", "goto", "if", "inline", "mutable", "namespace", "new", "noexcept", "not", "not_eq",
                        "nullptr", "operator", "or", "or_eq", "override", "private", "protected", "public",
                        "register", "reinterpret_cast", "requires", "restrict", "return", "sizeof", "static",
                        "static_assert", "static_cast", "struct", "switch", "template", "this", "thread_local",
                        "throw", "true", "try", "typedef", "typeid", "typename", "union", "using", "virtual",
                        "volatile", "while", "xor", "xor_eq"
                    ],
                    "type": [
                        "auto", "bool", "char", "char8_t", "char16_t", "char32_t", "double", "float", "int", "long",
                        "short", "signed", "unsigned", "void", "wchar_t", "size_t", "ssize_t", "ptrdiff_t",
                        "nullptr_t", "max_align_t", "int8_t", "int16_t", "int32_t", "int64_t", "intptr_t",
                        "intmax_t", "uint8_t", "uint16_t", "uint32_t", "uint64_t", "uintptr_t", "uintmax_t"
                    ]
                },
                "before": { "\\s*\\(|<[\\w:, *]*>\\(": "function" }
            }
        ],
        "lineComment": {
            "color": "comment",
            "endsWithLine": true,
            "rules": [{ "match": "\\\\$", "continues": true }]
        },
        "blockComment": { "color": "comment", "end": "*/" },
        "directive": {
            "endsWithLine": true,
            "rules": [
                { "match": "\\\\$", "continues": true },
                { "match": "\\b(defined|__has_include|__has_cpp_attribute)\\b", "color": "directive" },
                { "include": "code" }
            ]
        },
        "include": {
            "endsWithLine": true,
            "rules": [
                { "match": "<[^>]*>", "color": "string" },
                { "include": "directive" }
            ]
        },
        "rawString": { "color": "string", "end": ")$1\"" },
        "string": {
            "color": "string",
            "endsWithLine": true,
            "rules": [{ "match": "\"", "pop": true }, { "include": "escapes" }]
        },
        "character": {
            "color": "string",
            "endsWithLine": true,
            "rules": [{ "match": "'", "pop": true }, { "include": "escapes" }]
        },
        "escapes": [
            { "match": "\\\\$", "color": "escape", "continues": true },
            {
                "match": "\\\\(?:[0-7]{1,3}|x[\\da-fA-F]+|u[\\da-fA-F]{4}|U[\\da-fA-F]{8}|[uxoN]\\{[^}\"]*\\}|.)",
                "color": "escape"
            }
        ]
    }
}
)json";

constexpr std::string_view cSharp = R"json({
    "files": ["*.cs", "*.csx"],
    "comment": { "line": "//", "block": ["/*", "*/"] },
    "pairs": ["()", "[]", "{}", "\"\"", "''"],

    "states": {
        "main": [
            { "match": "^\\s*#\\s*(region|endregion|error|warning|pragma|line|nullable)\\b", "color": "directive", "push": "directiveText" },
            { "match": "^\\s*#\\s*\\w*", "color": "directive", "push": "directive" },
            { "include": "code" }
        ],
        "code": [
            { "match": "//.*", "color": "comment" },
            { "match": "/\\*", "color": "comment", "push": "blockComment" },

            // Strings: """raw""", @"verbatim" and "usual" ones, and the same
            // with $ and code in { } in them.
            { "match": "\\$\\$+(\"{3,})", "color": "string", "push": "rawWithDoubleHoles" },
            { "match": "\\$(\"{3,})", "color": "string", "push": "rawWithHoles" },
            { "match": "(\"{3,})", "color": "string", "push": "raw" },
            { "match": "(?:\\$@|@\\$)\"", "color": "string", "push": "verbatimWithHoles" },
            { "match": "@\"", "color": "string", "push": "verbatim" },
            { "match": "\\$\"", "color": "string", "push": "stringWithHoles" },
            { "match": "\"", "color": "string", "push": "string" },
            { "match": "'", "color": "string", "push": "character" },

            { "match": "0[xXbB][\\da-fA-F_]+[uUlL]*", "color": "number" },
            { "match": "(?:\\d[\\d_]*)?\\.?\\d[\\d_]*(?:[eE][+-]?\\d+)?[fFdDmMuUlL]*", "color": "number" },
            {
                "match": "@?[^\\W\\d]\\w*",
                "words": {
                    "keyword": [
                        "abstract", "and", "as", "async", "await", "base", "break", "case", "catch", "checked",
                        "class", "const", "continue", "default", "delegate", "do", "else", "enum", "event",
                        "explicit", "extern", "false", "finally", "fixed", "for", "foreach", "get", "goto", "if",
                        "implicit", "in", "init", "interface", "internal", "is", "lock", "nameof", "namespace",
                        "new", "not", "null", "operator", "or", "out", "override", "params", "partial", "private",
                        "protected", "public", "readonly", "record", "ref", "required", "return", "sealed", "set",
                        "sizeof", "stackalloc", "static", "struct", "switch", "this", "throw", "true", "try",
                        "typeof", "unchecked", "unsafe", "using", "virtual", "volatile", "when", "where", "while",
                        "with", "yield"
                    ],
                    "type": [
                        "bool", "byte", "char", "decimal", "double", "dynamic", "float", "int", "long", "nint",
                        "nuint", "object", "sbyte", "short", "string", "uint", "ulong", "ushort", "var", "void"
                    ]
                },
                "before": { "\\s*\\(|<[\\w., ?\\[\\]]*>\\(": "function" }
            }
        ],
        "blockComment": { "color": "comment", "end": "*/" },
        "directive": { "endsWithLine": true, "rules": [{ "include": "code" }] },
        "directiveText": { "endsWithLine": true, "rules": [{ "match": "//.*", "color": "comment" }] },

        "string": {
            "color": "string",
            "endsWithLine": true,
            "rules": [{ "match": "\"(?:u8)?", "pop": true }, { "include": "escapes" }]
        },
        "character": {
            "color": "string",
            "endsWithLine": true,
            "rules": [{ "match": "'", "pop": true }, { "include": "escapes" }]
        },
        "escapes": [
            { "match": "\\\\(?:x[\\da-fA-F]{1,4}|u[\\da-fA-F]{4}|U[\\da-fA-F]{8}|.)", "color": "escape" }
        ],
        "verbatim": {
            "color": "string",
            "rules": [{ "match": "\"\"", "color": "escape" }, { "match": "\"(?:u8)?", "pop": true }]
        },
        "raw": { "color": "string", "end": "$1" },

        "stringWithHoles": {
            "color": "string",
            "endsWithLine": true,
            "rules": [
                { "match": "\\{\\{|\\}\\}", "color": "escape" },
                { "match": "\\{", "color": "escape", "push": "holeInLine" },
                { "include": "string" }
            ]
        },
        "verbatimWithHoles": {
            "color": "string",
            "rules": [
                { "match": "\\{\\{|\\}\\}", "color": "escape" },
                { "match": "\\{", "color": "escape", "push": "hole" },
                { "include": "verbatim" }
            ]
        },
        "rawWithHoles": {
            "color": "string",
            "end": "$1",
            "rules": [{ "match": "\\{", "color": "escape", "push": "hole" }]
        },
        "rawWithDoubleHoles": {
            "color": "string",
            "end": "$1",
            "rules": [{ "match": "\\{\\{", "color": "escape", "push": "doubleHole" }]
        },
        "hole": [
            { "match": "\\}", "color": "escape", "pop": true },
            { "match": "\\{", "push": "braces" },
            { "include": "code" }
        ],
        "holeInLine": { "endsWithLine": true, "rules": [{ "include": "hole" }] },
        "doubleHole": [
            { "match": "\\}\\}", "color": "escape", "pop": true },
            { "match": "\\{", "push": "braces" },
            { "include": "code" }
        ],
        "braces": [
            { "match": "\\}", "pop": true },
            { "match": "\\{", "push": "braces" },
            { "include": "code" }
        ]
    }
}
)json";

constexpr std::string_view json = R"json({
    "files": ["*.json", "*.jsonc"],
    "comment": { "line": "//", "block": ["/*", "*/"] },
    "pairs": ["[]", "{}", "\"\""],

    "states": {
        "main": [
            { "match": "//.*", "color": "comment" },
            { "match": "/\\*", "color": "comment", "push": "comment" },
            { "match": "\"(?:[^\"\\\\]|\\\\.)*\"", "before": { "\\s*:": "type" }, "color": "string" },
            { "match": "\"", "color": "string", "push": "unfinished" },
            { "match": "-?\\d[\\w.+-]*", "color": "number" },
            { "match": "\\w+", "words": { "keyword": ["true", "false", "null"] } }
        ],
        "comment": { "color": "comment", "end": "*/" },
        "unfinished": {
            "color": "string",
            "endsWithLine": true,
            "rules": [{ "match": "\\\\.", "color": "escape" }]
        }
    }
}
)json";

} // namespace

const std::vector<BuiltInLanguage> builtInLanguages = {{"cpp", cpp}, {"csharp", cSharp}, {"json", json}};

std::string newLanguageFile(std::string_view pattern)
{
    // As text in JSON.
    return std::string(languageFileHelp) + "{\n    \"files\": [" + Json(pattern).write(false) + R"json(],
    "comment": { "line": "//", "block": ["/*", "*/"] },
    "pairs": ["()", "[]", "{}", "\"\""],

    "states": {
        "main": [
            { "match": "//.*", "color": "comment" },
            { "match": "/\\*", "color": "comment", "push": "comment" },
            { "match": "\"", "color": "string", "push": "string" },
            { "match": "\\d[\\w.]*", "color": "number" },
            {
                "match": "[^\\W\\d]\\w*",
                "words": {
                    "keyword": ["if", "else", "for", "while", "return"],
                    "type": ["int", "float", "bool"]
                },
                "before": { "\\s*\\(": "function" }
            }
        ],
        "comment": { "color": "comment", "end": "*/" },
        "string": {
            "color": "string",
            "endsWithLine": true,
            "rules": [
                { "match": "\"", "pop": true },
                { "match": "\\\\.", "color": "escape" }
            ]
        }
    }
}
)json";
}

} // namespace osmium::editor
