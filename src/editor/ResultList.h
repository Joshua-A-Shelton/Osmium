#pragma once

// Lines that were found in files, as rows: each file, and below it its lines.
// The Search panel (spec §10.6) and the References panel (§8.1) show one;
// what's in it is up to the classes derived from this.

#include "project/FileList.h"
#include "project/FileSearch.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>
#include <vector>

namespace osmium::editor {

class ResultList
{
public:
    virtual ~ResultList() = default;

    struct Row
    {
        const project::FileMatches* file;
        std::optional<size_t> line; // among FileMatches::lines; none: the file itself
    };
    size_t rowCount() const;
    Row row(size_t index) const;
    size_t selected() const; // stays on the same line when others come or go
    void select(size_t row);
    void moveSelection(long rows);
    bool isCollapsed(const project::FileMatches& file) const;
    void toggle(size_t row); // shows or hides a file's lines
    void removeSelected();   // leaves out that line or file
    // Selects the next or previous line, going round at the end. False if
    // there are none.
    bool selectNextLine(bool forward);

    std::string_view nameOf(const project::FileMatches& file) const // as listed
    {
        return files()[file.index];
    }
    // Something to say about a row, at its end.
    virtual std::string_view wordFor(const Row&) const
    {
        return {};
    }

protected:
    ResultList() = default;
    ResultList(const ResultList&) = delete; // jobs refer back to them
    ResultList& operator=(const ResultList&) = delete;

    // In the order of the files' indexes.
    virtual const std::vector<project::FileMatches>& found() const = 0;
    virtual const project::FileList& files() const = 0; // asked only if something was found
    virtual void leaveOut(const Row& row) = 0;          // and calls rowsChanged()
    virtual void changed() = 0; // there's something new to see

    void rowsChanged(); // after found() changed
    void forgetRows()   // which was selected, and which are collapsed
    {
        collapsed.clear();
        selection = {};
    }
    // The files have other indexes now.
    void renumber(const std::function<size_t(size_t)>& indexOf);

    // A row, whatever the others are: which file in the list, and which of
    // its lines.
    struct Place
    {
        size_t file = 0;
        std::optional<uint32_t> line;
    };
    Place placeOf(size_t row) const;
    size_t rowOf(const Place& place) const;
    Place selection;

private:
    const std::vector<size_t>& firstRows() const;

    std::vector<size_t> collapsed;         // files, by their index in the list; sorted
    mutable std::vector<size_t> rowStarts; // each file's row, and the number of all; empty: to be counted
};

// The same without one of its lines.
project::FileMatches withoutLine(const project::FileMatches& file, size_t line);

} // namespace osmium::editor
