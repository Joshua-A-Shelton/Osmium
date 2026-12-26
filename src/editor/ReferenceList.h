#pragma once

// Where a name is used, declared and defined, in all files (spec §8.1): what
// the References panel shows. It's what a language server found when it was
// asked. The rows move along with edits, and what's deleted goes.

#include "core/File.h"
#include "editor/FileSession.h"
#include "editor/LanguageServers.h"
#include "editor/ResultList.h"
#include "lsp/Protocol.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace osmium::editor {

class ReferenceList : public ResultList
{
public:
    using Reference = LanguageServers::Reference;

    struct Host
    {
        std::function<void(FileSession::Job)> runInBackground;
        std::function<void()> changed; // there's something new to see
    };

    ReferenceList(Host host, FileSession& session);

    enum class Kind
    {
        References,
        MacroDefinitions, // that have the name in them
    };
    struct Content
    {
        std::string name; // that they're of
        Kind kind = Kind::References;
        std::filesystem::path folder; // only what's in it is listed; empty for everything
        std::vector<Reference> references;
        lsp::PositionEncoding encoding = lsp::PositionEncoding::Utf8;
        bool isCut = false;     // there are more
        bool isPartial = false; // there will be more, once the server knows all files
    };
    struct Counts
    {
        size_t inside = 0; // the folder
        size_t outside = 0;
    };
    static Counts count(const Content& content);
    // Shows this instead, once the files are read, and then calls `shown`. If
    // it's what's shown already, but with more in it (`isSame`), then what was
    // left out stays out, and the selected and collapsed rows stay so.
    void show(Content content, bool isSame, std::function<void()> shown);
    // There won't be more after all.
    void setWhole();
    void clear();

    // Files may have been opened, edited or closed: call this after that, and
    // before anything else here. Whether something is different now.
    bool update();
    // The same for a file that Osmium changed on disk: one edit after another.
    void changedOnDisk(const std::filesystem::path& file, const std::vector<ReplacedText>& edits);

    // These places are about to be changed from one name to another. If it's a
    // list of that name, it goes by the new one, until undoRename().
    struct Places
    {
        std::filesystem::path file;
        std::vector<TextRange> places; // in order
    };
    void rename(const std::string& from, const std::string& to, const std::vector<Places>& changed);
    void undoRename();

    std::string summary() const; // what's at the top: how many there are, and of what
    bool isPartial() const
    {
        return content.isPartial;
    }
    struct Target
    {
        std::filesystem::path file;
        TextRange range;
        std::string text;  // that's there
        size_t line;       // from 0
    };
    Target target(const Row& row) const; // which must have a line

    std::string_view wordFor(const Row& row) const override;

private:
    struct Place
    {
        TextRange range;
        Reference::Kind kind;
        bool isLeftOut = false;
    };
    struct File
    {
        std::filesystem::path path;
        std::vector<Place> places; // in order
        bool isLeftOut = false;
        std::vector<size_t> shown; // the places that are its matches
        // While it's open.
        uint64_t number = 0;
        uint64_t version = 0;              // of its TextRanges
        std::vector<TextRange> savedRanges; // in the text that's on disk
    };
    // What a worker makes of the content.
    struct Read
    {
        std::vector<File> files;
        std::vector<project::FileMatches> found;
    };

    static project::FileMatches linesOf(File& file, const buffer::Rope& text);
    void leaveOutLines(size_t file);
    void replaceFound(size_t file, project::FileMatches matches);
    void take(Read read, bool isSame);
    void follow(size_t file, FileSession::File& open);
    void readAgain(size_t file);
    void letGo();

    // As a ResultList.
    const std::vector<project::FileMatches>& found() const override
    {
        return foundInFiles;
    }
    const project::FileList& files() const override
    {
        return names;
    }
    void leaveOut(const Row& row) override;
    void changed() override
    {
        host.changed();
    }

    Host host;
    FileSession& session;
    Content content; // without its references
    std::string nameBefore; // the latest rename, if it was of this
    size_t outside = 0;
    std::vector<File> fileList; // in the file tree's order
    std::map<std::filesystem::path, size_t> fileAt; // in the list
    project::FileList names;    // of all of them
    std::vector<project::FileMatches> foundInFiles;
    uint64_t round = 0; // what older jobs have to say doesn't count
};

} // namespace osmium::editor
