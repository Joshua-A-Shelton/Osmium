#pragma once

// The languages there are (spec §8.4): those Osmium comes with, and the
// user's own, languages/<name>.json in the configuration folder. One of the
// user's takes the place of a built-in one with the same name, and its
// patterns for file names count before theirs.

#include "core/Error.h"
#include "editor/Language.h"
#include "editor/Lexer.h"

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace osmium::editor {

class Languages
{
public:
    Languages(); // the built-in ones

    // Reads the user's, from this folder (it needn't be there). Returns a
    // message for each mistake. A file that can't be read at all changes
    // nothing.
    std::vector<std::string> load(const std::filesystem::path& folder);

    // For a file with this name; null if there's no language for it. It's the
    // same one until the languages are loaded again.
    std::shared_ptr<Lexer> lexerFor(const std::filesystem::path& file);
    std::shared_ptr<const Language> languageFor(const std::filesystem::path& file) const; // the same

    // The language file to edit for a file with this name, in this folder. If
    // it doesn't exist yet, it's made: a copy of the built-in one, or of a
    // simple example.
    Result<std::filesystem::path> fileFor(const std::filesystem::path& file, const std::filesystem::path& folder) const;

private:
    struct Entry
    {
        std::shared_ptr<const Language> language;
        std::shared_ptr<Lexer> lexer; // once it's needed
        bool isBuiltIn = false;
    };
    size_t find(const std::filesystem::path& file) const; // in `entries`; their number if there's none

    std::vector<Entry> entries; // the first that fits counts
};

} // namespace osmium::editor
