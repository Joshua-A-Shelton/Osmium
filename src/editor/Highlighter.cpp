#include "editor/Highlighter.h"

#include <algorithm>
#include <functional>
#include <string>
#include <utility>

namespace osmium::editor {

namespace {

constexpr size_t workBytes = 4 * 1024 * 1024; // of text, for a worker at a time

// Calls `visit` with each line from this one on, without its '\n', until it
// returns false.
void eachLine(const buffer::Rope& text, size_t line, const std::function<bool(std::string_view)>& visit)
{
    constexpr size_t largestPiece = 64 * 1024;
    constexpr size_t mostKept = Lexer::longestLine + 1; // of a line; the lexer doesn't look at more
    std::string kept; // of one that isn't in one piece
    auto keep = [&](std::string_view part) { kept += part.substr(0, mostKept - std::min(mostKept, kept.size())); };
    size_t piece = 1024; // at first, as most often only a line or two are read
    for (size_t at = text.lineStart(line); at < text.size(); piece = std::min(2 * piece, largestPiece))
    {
        size_t end = std::min(text.size(), at + piece);
        for (std::string_view chunk : text.chunks(at, end))
        {
            for (size_t lineEnd = chunk.find('\n'); lineEnd != std::string_view::npos; lineEnd = chunk.find('\n'))
            {
                std::string_view whole = chunk.substr(0, lineEnd);
                if (!kept.empty())
                {
                    keep(whole);
                    whole = kept;
                }
                if (!visit(whole))
                {
                    return;
                }
                kept.clear();
                chunk.remove_prefix(lineEnd + 1);
            }
            keep(chunk);
        }
        at = end;
    }
    visit(kept); // the last one
}

} // namespace

void LineNumbers::replace(size_t line, size_t removed, size_t added, uint32_t number)
{
    while (before.size() > line)
    {
        after.push_back(before.back());
        before.pop_back();
    }
    while (before.size() < line)
    {
        before.push_back(after.back());
        after.pop_back();
    }
    after.resize(after.size() - std::min(removed, after.size()));
    before.resize(before.size() + added, number);
}

Highlighter::Highlighter(Buffer& highlighted) : buffer(highlighted)
{
    buffer.watch(*this);
}

Highlighter::~Highlighter()
{
    buffer.unwatch(*this);
}

void Highlighter::setLexer(std::shared_ptr<Lexer> newLexer)
{
    if (newLexer == lexer)
    {
        return;
    }
    lexer = std::move(newLexer);
    workLexer.reset();
    lines.assign(lexer ? buffer.text().lineCount() : 0, unknown);
    checks = 0;
    if (lexer)
    {
        lines[0] = Lexer::start;
        firstCheck = 0;
        check(0);
    }
    ++changes;
}

void Highlighter::read(size_t line, std::string_view text, std::vector<Lexer::Token>& tokens)
{
    tokens.clear();
    uint32_t state = lexer && line < lines.size() ? lines[line] & ~toCheck : unknown;
    if (state != unknown)
    {
        lexer->read(text, state, &tokens);
    }
}

void Highlighter::check(size_t line)
{
    if (lines[line] == unknown)
    {
        return; // what's before it isn't done yet, and will come here
    }
    checks += lines[line] & toCheck ? 0 : 1;
    lines[line] |= toCheck;
    firstCheck = std::min(firstCheck, line);
}

std::optional<size_t> Highlighter::firstToCheck()
{
    if (checks == 0)
    {
        firstCheck = lines.size();
        return std::nullopt;
    }
    while (!(lines[firstCheck] & toCheck))
    {
        ++firstCheck;
    }
    return firstCheck;
}

bool Highlighter::setAfter(size_t line, Lexer::State state)
{
    if (lines[line] & toCheck)
    {
        lines[line] &= ~toCheck;
        --checks;
    }
    if (line + 1 == lines.size())
    {
        return false;
    }
    uint32_t& next = lines[line + 1];
    if ((next & ~toCheck) != state)
    {
        next = state | (next & toCheck);
        check(line + 1);
    }
    return next & toCheck;
}

void Highlighter::replaced(size_t offset, size_t, size_t inserted)
{
    if (!lexer)
    {
        return;
    }
    const buffer::Rope& text = buffer.text(); // as it is now
    size_t line = text.lineOf(offset);
    size_t added = text.lineOf(offset + inserted) - line;
    size_t removed = lines.size() + added - text.lineCount();
    for (size_t i = 1; i <= removed; ++i)
    {
        checks -= lines[line + i] & toCheck ? 1 : 0;
    }
    lines.replace(line + 1, removed, added, unknown);
    // Those after it have moved, but that line is checked before them; if its
    // state isn't known, one before it is.
    firstCheck = std::min(firstCheck, line);
    check(line);
    editedAt = std::min(editedAt, line);
}

void Highlighter::catchUp(size_t bytes)
{
    while (std::optional<size_t> first = bytes > 0 ? firstToCheck() : std::nullopt)
    {
        size_t line = *first;
        eachLine(buffer.text(), line, [&](std::string_view text) {
            bool goesOn = setAfter(line, lexer->read(text, lines[line] & ~toCheck, nullptr));
            ++line;
            bytes -= std::min(bytes, text.size() + 1);
            return goesOn && bytes > 0;
        });
    }
}

std::optional<Highlighter::Work> Highlighter::startWork()
{
    std::optional<size_t> line = working ? std::nullopt : firstToCheck();
    if (!line)
    {
        return std::nullopt;
    }
    working = true;
    editedAt = lines.size();
    std::shared_ptr<Lexer> own = workLexer ? std::move(workLexer) : lexer->another();
    workLexer.reset();
    return Work{buffer.text(), *line, lines[*line] & ~toCheck, std::move(own)};
}

Highlighter::Found Highlighter::run(Work work)
{
    Found found = {work.line, {}, std::move(work.lexer)};
    size_t bytes = 0;
    eachLine(work.text, work.line, [&](std::string_view text) {
        work.state = found.lexer->read(text, work.state, nullptr);
        found.after.push_back(work.state);
        bytes += text.size() + 1;
        return bytes < workBytes;
    });
    return found;
}

void Highlighter::finish(Found found)
{
    working = false;
    if (!lexer || !lexer->isLike(*found.lexer))
    {
        return; // it's in another language now
    }
    // Those from the edited line on are different, or somewhere else.
    size_t end = std::min(editedAt, found.line + found.after.size());
    for (size_t line = found.line; line < end; ++line)
    {
        setAfter(line, found.after[line - found.line]);
    }
    ++changes;
    if (firstToCheck())
    {
        workLexer = std::move(found.lexer);
    }
}

} // namespace osmium::editor
