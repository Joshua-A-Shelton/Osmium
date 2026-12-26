#include "editor/NameSearch.h"

#include "buffer/TextSearch.h"
#include "core/Characters.h"
#include "project/FileList.h"
#include "project/FileSearch.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <iterator>
#include <limits>
#include <optional>
#include <utility>

namespace osmium::editor {

namespace {

// A job searches files for so long, and then the next one goes on.
constexpr std::chrono::milliseconds jobTime{30};

// What a line's directive is: "define" for "  # define X 1"; empty if it has none.
// `end` is where that ends.
std::string_view directiveOf(std::string_view line, size_t& end)
{
    size_t at = std::min(line.find_first_not_of(" \t"), line.size());
    if (at == line.size() || line[at] != '#')
    {
        return {};
    }
    at = std::min(line.find_first_not_of(" \t", at + 1), line.size());
    end = std::min(line.find_first_of(" \t(\"<", at), line.size());
    return line.substr(at, end - at);
}

bool isNameCharacter(char c)
{
    return static_cast<unsigned char>(c) >= 0x80 || isWordCharacter(static_cast<unsigned char>(c));
}

// Where a macro's definition begins: after its name and its parameters. Nothing
// if one of those is called `name`.
std::optional<size_t> definitionStart(std::string_view line, size_t at, std::string_view name)
{
    auto skipName = [&] {
        size_t start = at;
        while (at < line.size() && isNameCharacter(line[at]))
        {
            ++at;
        }
        return line.substr(start, at - start);
    };
    at = std::min(line.find_first_not_of(" \t", at), line.size());
    skipName();
    if (at < line.size() && line[at] == '(')
    {
        while (at < line.size() && line[at] != ')')
        {
            if (!isNameCharacter(line[at]))
            {
                ++at;
            }
            else if (skipName() == name)
            {
                return std::nullopt;
            }
        }
    }
    return at;
}

bool continues(std::string_view line)
{
    line.remove_suffix(line.ends_with('\r') ? 1 : 0);
    return line.ends_with('\\');
}

} // namespace

NamesInText findNames(std::string_view text, const std::string& name, Lexer& lexer)
{
    NamesInText found;
    const std::atomic<bool> never = false;
    buffer::Searcher searcher({.text = name, .matchCase = true, .wholeWords = true});
    std::vector<TextRange> matches = searcher.findAll(text, never, std::numeric_limits<size_t>::max()).matches;
    Lexer::State state = Lexer::start;
    std::vector<Lexer::Token> tokens;
    bool isInMacro = false;    // the line goes on with a definition
    bool isMacroCounted = false;
    size_t lineStart = 0;
    for (auto match = matches.begin(); match != matches.end();)
    {
        size_t lineEnd = std::min(text.find('\n', lineStart), text.size());
        std::string_view line = text.substr(lineStart, lineEnd - lineStart);
        tokens.clear();
        Lexer::State before = state;
        state = lexer.read(line, state, &tokens);

        size_t definition = 0;
        size_t directiveEnd = 0;
        std::string_view directive = before == Lexer::start ? directiveOf(line, directiveEnd) : std::string_view();
        bool isInclude = directive == "include" || directive == "include_next" || directive == "import" ||
                         directive == "embed";
        if (directive == "define")
        {
            std::optional<size_t> start = definitionStart(line, directiveEnd, name);
            isInMacro = start.has_value();
            isMacroCounted = false;
            definition = start.value_or(0);
        }
        auto token = tokens.begin();
        for (; match != matches.end() && match->start < lineEnd; ++match)
        {
            size_t at = match->start - lineStart;
            token = std::find_if(token, tokens.end(), [&](const Lexer::Token& each) { return each.end > at; });
            if (token == tokens.end())
            {
                continue; // in the part of a very long line that isn't looked at
            }
            if (!isCode(token->kind))
            {
                if (!isInclude || token->kind == TextKind::Comment)
                {
                    found.inComments.push_back(*match);
                }
            }
            else if (isInMacro && at >= definition)
            {
                found.inMacros.push_back(*match);
                found.macros += std::exchange(isMacroCounted, true) ? 0 : 1;
            }
        }
        isInMacro = isInMacro && continues(line);
        if (lineEnd == text.size())
        {
            break;
        }
        lineStart = lineEnd + 1;
    }
    return found;
}

// --- In all files -----------------------------------------------------------------

struct NameSearch::Run
{
    What what;
    std::function<void(std::vector<Found> found)> done;
    std::vector<std::filesystem::path> files;
    std::shared_ptr<Lexer> lexer;
    std::atomic<size_t> next = 0; // the first file no job has taken
    std::atomic<bool> cancelled = false;

    // The main thread's.
    size_t jobs = 0; // under way
    std::vector<Found> found;
};

NameSearch::NameSearch(Host searchHost) : host(std::move(searchHost))
{
}

NameSearch::~NameSearch()
{
    stop();
}

void NameSearch::stop()
{
    if (current)
    {
        std::exchange(current, nullptr)->cancelled = true;
    }
}

void NameSearch::start(What what, std::function<void(std::vector<Found> found)> done)
{
    stop();
    current = std::make_shared<Run>();
    current->what = std::move(what);
    current->done = std::move(done);
    host.runInBackground([this, run = current, userFile = host.userIgnoreFile]() -> std::function<void()> {
        // On a worker: `this` is only passed along, not used.
        const std::filesystem::path& folder = run->what.folder;
        project::FileList list = project::listFiles(folder, userFile, run->cancelled);
        for (size_t i = 0; i < list.size() && !run->cancelled; ++i)
        {
            std::filesystem::path path = folder / std::u8string(list[i].begin(), list[i].end());
            std::shared_ptr<const Language> language = run->what.languages.languageFor(path);
            if (language && language->name == run->what.language)
            {
                run->lexer = run->lexer ? run->lexer : std::make_shared<Lexer>(language);
                run->files.push_back(std::move(path));
            }
        }
        return [this, run] {
            if (!run->cancelled)
            {
                run->jobs = std::clamp<size_t>(run->files.size(), 1, std::max<size_t>(host.workers, 1));
                for (size_t i = 0; i < run->jobs; ++i)
                {
                    submit(run);
                }
            }
        };
    });
}

void NameSearch::submit(const std::shared_ptr<Run>& run)
{
    host.runInBackground([this, run]() -> std::function<void()> {
        std::shared_ptr<Lexer> lexer = run->lexer ? run->lexer->another() : nullptr;
        std::vector<Found> found;
        auto end = std::chrono::steady_clock::now() + jobTime;
        while (!run->cancelled && std::chrono::steady_clock::now() < end)
        {
            size_t index = run->next++;
            if (index >= run->files.size())
            {
                break;
            }
            const std::filesystem::path& path = run->files[index];
            auto open = run->what.open.find(path);
            std::optional<std::string> text =
                open != run->what.open.end() ? open->second.text() : project::textToSearch(path);
            if (!text || !text->contains(run->what.name))
            {
                continue;
            }
            Found inFile = {path, findNames(*text, run->what.name, *lexer), {}};
            if (!inFile.names.inMacros.empty())
            {
                buffer::Rope rope(*text);
                for (const TextRange& range : inFile.names.inMacros)
                {
                    inFile.inMacros.push_back({lsp::positionOf(rope, range.start, lsp::PositionEncoding::Utf8),
                                               lsp::positionOf(rope, range.end, lsp::PositionEncoding::Utf8)});
                }
            }
            if (!inFile.names.inComments.empty() || !inFile.names.inMacros.empty())
            {
                found.push_back(std::move(inFile));
            }
        }
        return [this, run, found = std::move(found)] {
            if (run->cancelled)
            {
                return;
            }
            std::ranges::copy(found, std::back_inserter(run->found));
            if (run->next < run->files.size())
            {
                submit(run);
            }
            else if (--run->jobs == 0)
            {
                current = nullptr;
                run->done(std::move(run->found));
            }
        };
    });
}

} // namespace osmium::editor
