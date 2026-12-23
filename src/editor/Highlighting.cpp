#include "editor/Highlighting.h"

#include <memory>
#include <optional>
#include <utility>

namespace osmium::editor {

namespace {

// Less than two milliseconds, so that what's typed has its colors at once.
constexpr size_t bytesAtOnce = 256 * 1024;

} // namespace

Highlighting::Highlighting(Host highlightingHost, FileSession& files, Languages& known)
    : host(std::move(highlightingHost)), session(files), languages(known)
{
}

void Highlighting::update()
{
    for (const std::unique_ptr<FileSession::File>& file : session.files())
    {
        file->highlighter.setLexer(languages.lexerFor(file->buffer.path()));
        file->highlighter.catchUp(bytesAtOnce);
        std::optional<Highlighter::Work> work = file->highlighter.startWork();
        if (!work)
        {
            continue;
        }
        auto shared = std::make_shared<Highlighter::Work>(std::move(*work)); // as a job can be copied
        host.runInBackground([this, number = file->number, shared]() -> std::function<void()> {
            // On a worker: `this` is only passed along, not used.
            auto found = std::make_shared<Highlighter::Found>(Highlighter::run(std::move(*shared)));
            return [this, number, found] {
                if (FileSession::File* highlighted = session.find(number))
                {
                    highlighted->highlighter.finish(std::move(*found));
                    host.changed();
                }
            };
        });
    }
}

} // namespace osmium::editor
