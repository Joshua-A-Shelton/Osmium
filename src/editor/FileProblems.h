#pragma once

// The problems a language server has reported in an open file (spec §8.1).
// They stay with the text they're about while it's edited, until the server
// has looked at it again.

#include "editor/Buffer.h"
#include "lsp/Protocol.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace osmium::editor {

struct Problem
{
    TextRange range; // may be empty
    lsp::Severity severity = lsp::Severity::Error;
    std::string message;
    std::string source; // "clang", say; may be empty

    bool isHint() const // which isn't something to be gone through
    {
        return severity == lsp::Severity::Information || severity == lsp::Severity::Hint;
    }
    bool touches(size_t offset) const
    {
        return offset >= range.start && offset <= range.end;
    }
};

class FileProblems : private TextWatcher
{
public:
    explicit FileProblems(Buffer& buffer); // which must outlive it
    ~FileProblems() override;
    FileProblems(const FileProblems&) = delete;
    FileProblems& operator=(const FileProblems&) = delete;

    // Sorted by where they start; the worst first, where several do.
    std::span<const Problem> all() const
    {
        return problems;
    }
    void set(std::vector<Problem> reported);
    // The nearest error or warning that starts after `offset`, or before it.
    const Problem* next(size_t offset, bool forward) const;
    size_t errorCount() const
    {
        return errors;
    }
    size_t warningCount() const
    {
        return warnings;
    }
    // Another one whenever they're set, but not when an edit moves them.
    uint64_t version() const
    {
        return changes;
    }

private:
    void replaced(size_t offset, size_t removed, size_t inserted) override; // as TextWatcher
    void count();

    Buffer& buffer;
    std::vector<Problem> problems;
    size_t errors = 0;
    size_t warnings = 0;
    uint64_t changes = 0;
};

} // namespace osmium::editor
