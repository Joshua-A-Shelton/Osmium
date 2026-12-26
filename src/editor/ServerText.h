#pragma once

// What a language server knows of an open file's text (spec §8.1). The server
// has a copy of its own; this notes each edit, in the form it's told in.

#include "editor/Buffer.h"
#include "lsp/Client.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace osmium::editor {

class ServerText : private TextWatcher
{
public:
    explicit ServerText(Buffer& buffer); // which must outlive it
    ~ServerText() override;
    ServerText(const ServerText&) = delete;
    ServerText& operator=(const ServerText&) = delete;

    // The server with this number has been given the text as it is now.
    void start(uint64_t server, const lsp::ServerCapabilities& capabilities, int64_t version);
    void stop();
    uint64_t server() const // 0 for none
    {
        return serverNumber;
    }
    const std::filesystem::path& path() const // that it was given
    {
        return givenPath;
    }
    int64_t version() const
    {
        return givenVersion;
    }
    bool hasChanges() const // that it hasn't been told
    {
        return isWhole || !changes.empty();
    }
    // The text is what the server has again.
    void forgetChanges();
    // All of them; the server has the version with this number then.
    std::vector<lsp::TextChange> take(int64_t version);

private:
    void replaced(size_t offset, size_t removed, size_t inserted) override; // as TextWatcher

    Buffer& buffer;
    uint64_t serverNumber = 0;
    std::filesystem::path givenPath;
    int64_t givenVersion = 0;
    lsp::PositionEncoding encoding = lsp::PositionEncoding::Utf8;
    bool takesChanges = false;

    buffer::Rope known; // the text after `changes`, to work out the next one's place
    std::vector<lsp::TextChange> changes;
    size_t changedBytes = 0;
    bool isWhole = false; // the whole text is to be sent instead
};

} // namespace osmium::editor
