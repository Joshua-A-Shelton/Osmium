#pragma once

// The problems in all open files as rows (spec §8.1), for the Problems panel:
// each file that has some, and below it its problems, with hints last. Also
// what F8 goes to, and what the status line counts.

#include "editor/FileProblems.h"
#include "editor/FileSession.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <vector>

namespace osmium::editor {

class ProblemList
{
public:
    explicit ProblemList(const FileSession& files) : session(files)
    {
    }

    // After anything that may have changed a file or its problems, and before
    // anything else here. Whether something did.
    bool update();

    struct Row
    {
        const FileSession::File* file;
        const Problem* problem; // null: the row is the file itself
    };
    size_t rowCount() const;
    Row row(size_t index) const;
    size_t selected() const
    {
        return selection;
    }
    void select(size_t row);
    void moveSelection(long rows);
    size_t rowOfFile(size_t row) const; // the one above that has its file
    bool isCollapsed(const FileSession::File& file) const;
    void toggle(size_t row); // shows or hides a file's problems

    size_t errorCount() const
    {
        return errors;
    }
    size_t warningCount() const
    {
        return warnings;
    }

    struct Place
    {
        uint64_t file;
        size_t offset;
        bool operator==(const Place&) const = default;
    };
    // The next error or warning after that place (or before it), on to the
    // next file and around. Without a place, the first of all.
    std::optional<Place> next(std::optional<Place> from, bool forward) const;

private:
    struct Group
    {
        const FileSession::File* file;
        uint64_t version;
        std::filesystem::path path;
        std::vector<size_t> order; // of its problems
    };
    size_t rowsOf(const Group& group) const
    {
        return isCollapsed(*group.file) ? 1 : 1 + group.order.size();
    }
    // Which group a row is in, and where in it: 0 for the file itself.
    struct InGroup
    {
        size_t group;
        size_t index;
    };
    InGroup find(size_t row) const;

    const FileSession& session;
    std::vector<Group> groups; // by path
    std::vector<uint64_t> collapsed; // files' numbers
    size_t selection = 0;
    size_t errors = 0;
    size_t warnings = 0;
};

} // namespace osmium::editor
