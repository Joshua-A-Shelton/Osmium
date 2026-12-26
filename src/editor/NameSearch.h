#pragma once

// Where a name is in the texts that a language server doesn't rename it in
// (spec §8.1): comments, strings, and what macros are defined as. Which is which
// is told by the highlighting's rules.

#include "buffer/Rope.h"
#include "editor/Buffer.h"
#include "editor/Languages.h"
#include "editor/Lexer.h"
#include "lsp/Protocol.h"

#include <cstddef>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace osmium::editor {

struct NamesInText
{
    // Whole words, with the same capitals; not in the names of included files.
    std::vector<TextRange> inComments; // or in strings
    std::vector<TextRange> inMacros;   // in their definitions, but not a parameter
    size_t macros = 0;                 // so many of them
};
NamesInText findNames(std::string_view text, const std::string& name, Lexer& lexer);

// The same in all files of a folder that git doesn't ignore. One search at a time.
class NameSearch
{
public:
    // A job runs on another thread and returns what to do with its result,
    // which then runs on the main thread, but not after this is gone.
    using Job = std::function<std::function<void()>()>;
    struct Host
    {
        std::function<void(Job)> runInBackground;
        std::filesystem::path userIgnoreFile; // see project::Project
        size_t workers = 1;                   // that may search at the same time
    };
    struct What
    {
        std::string name;
        std::filesystem::path folder;
        std::string language; // only its files
        Languages languages;
        std::map<std::filesystem::path, buffer::Rope> open = {}; // texts that count instead of the files'
    };
    struct Found
    {
        std::filesystem::path file;
        NamesInText names;
        std::vector<lsp::Range> inMacros; // in UTF-8
    };

    explicit NameSearch(Host host);
    ~NameSearch();
    NameSearch(const NameSearch&) = delete; // jobs refer back to it
    NameSearch& operator=(const NameSearch&) = delete;

    // Stops the one before. `done` gets the files that have the name.
    void start(What what, std::function<void(std::vector<Found> found)> done);
    void stop();

private:
    struct Run;
    void submit(const std::shared_ptr<Run>& run);

    Host host;
    std::shared_ptr<Run> current;
};

} // namespace osmium::editor
