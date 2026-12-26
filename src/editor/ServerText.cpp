#include "editor/ServerText.h"

#include <utility>

namespace osmium::editor {

namespace {

// With more edits than this at once (replacing in the whole file, say),
// sending the text again is less work for both.
constexpr size_t mostChanges = 1000;

} // namespace

ServerText::ServerText(Buffer& text) : buffer(text)
{
    buffer.watch(*this);
}

ServerText::~ServerText()
{
    buffer.unwatch(*this);
}

void ServerText::start(uint64_t server, const lsp::ServerCapabilities& capabilities, int64_t version)
{
    stop();
    serverNumber = server;
    givenPath = buffer.path();
    givenVersion = version;
    encoding = capabilities.encoding;
    takesChanges = capabilities.takesChanges;
    known = buffer.text();
}

void ServerText::stop()
{
    serverNumber = 0;
    known = {};
    changes.clear();
    changedBytes = 0;
    isWhole = false;
}

void ServerText::replaced(size_t offset, size_t removed, size_t inserted)
{
    if (serverNumber == 0 || isWhole)
    {
        return;
    }
    changedBytes += inserted;
    if (!takesChanges || changes.size() == mostChanges || changedBytes > buffer.text().size())
    {
        isWhole = true;
        changes.clear();
        known = {};
        return;
    }
    changes.push_back({lsp::Range{lsp::positionOf(known, offset, encoding),
                                  lsp::positionOf(known, offset + removed, encoding)},
                       buffer.text().text(offset, offset + inserted)});
    known = buffer.text();
}

void ServerText::forgetChanges()
{
    if (serverNumber != 0)
    {
        known = buffer.text();
        changes.clear();
        changedBytes = 0;
        isWhole = false;
    }
}

std::vector<lsp::TextChange> ServerText::take(int64_t version)
{
    std::vector<lsp::TextChange> taken = std::exchange(changes, {});
    if (std::exchange(isWhole, false))
    {
        taken = {{std::nullopt, buffer.text().text()}};
        known = buffer.text();
    }
    changedBytes = 0;
    givenVersion = version;
    return taken;
}

} // namespace osmium::editor
