#include "editor/FolderReplace.h"

#include "project/FileReplace.h"

#include <format>
#include <span>
#include <string_view>
#include <utility>

namespace osmium::editor {

FolderReplace::FolderReplace(Host replaceHost, FileSession& openFiles)
    : host(std::move(replaceHost)), session(openFiles),
      changes(
          {
              .progress =
                  [this](bool isUndo, size_t files, size_t ofFiles) {
                      session.showMessage(
                          std::format("{}… {} of {} files", isUndo ? "Undoing" : "Replacing", files, ofFiles));
                  },
              .done = [this](const FileChanges::Outcome& outcome) { finished(outcome); },
              .changedOnDisk = host.changedOnDisk,
          },
          session)
{
}

void FolderReplace::replaceAll(const FolderSearch::Results& results, const std::string& replacement)
{
    if (isRunning() || results.found.empty())
    {
        return;
    }
    std::string with = replacement.empty() ? "nothing" : std::format("'{}'", replacement);
    if (!host.ask(std::format("Replace {} of '{}' in {} with {}?{}",
                              counted(results.matchCount, "match", "matches"), results.query.text,
                              counted(results.found.size(), "file", "files"), with,
                              results.isCut ? " There are more, which aren't listed." : "")))
    {
        return;
    }
    std::vector<FileChanges::Item> wanted;
    for (const project::FileMatches& file : results.found)
    {
        wanted.push_back({results.pathOf(file), file.matches});
    }
    changes.start(std::move(wanted), [what = project::Replacing{results.query, replacement}](
                                         std::string_view text, std::span<const TextRange> places) {
        return project::replaceMatches(text, what, places);
    });
}

void FolderReplace::finished(const FileChanges::Outcome& outcome)
{
    std::string files = counted(outcome.files, "file", "files");
    std::string message = outcome.isUndo ? std::format("Took back the replacement in {}", files)
                                         : std::format("Replaced {} in {}", outcome.places, files);
    host.done();
    session.showMessage(message + whatWasLeft(outcome), outcome.failed > 0);
}

} // namespace osmium::editor
