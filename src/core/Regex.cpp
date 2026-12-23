#include "core/Regex.h"

#include "core/RegexProgram.h"
#include "core/RegexTable.h"

#include <algorithm>
#include <cstdint>
#include <span>
#include <utility>

namespace osmium {

using regex::Beside;
using regex::Instruction;
using regex::Program;
using regex::Table;

Result<Regex> Regex::compile(std::string_view pattern, Options options)
{
    Result<regex::Programs> programs = regex::compile(pattern, options.matchCase, options.wholeWords);
    if (!programs)
    {
        return std::unexpected(std::move(programs.error()));
    }
    return Regex(std::make_shared<const regex::Programs>(std::move(*programs)));
}

size_t Regex::groupCount() const
{
    return programs->groups;
}

std::optional<size_t> Regex::groupNamed(std::string_view name) const
{
    auto found = std::ranges::find(programs->groupNames, name);
    if (name.empty() || found == programs->groupNames.end())
    {
        return std::nullopt;
    }
    return static_cast<size_t>(found - programs->groupNames.begin()) + 1;
}

// --- Groups -----------------------------------------------------------------------

namespace {

constexpr size_t unset = SIZE_MAX;

// The program is run at all of the instructions it could be at, side by
// side. Each has its own marks: where groups began and ended on the way there.
class GroupFinder
{
public:
    GroupFinder(const Program& regexProgram, size_t groups, std::string_view searched)
        : program(regexProgram), text(searched), markCount(2 * (groups + 1)), visited(regexProgram.code.size(), unset),
          marks(markCount, unset)
    {
    }

    std::vector<size_t> run(RegexMatch match)
    {
        Threads now;
        Threads later;
        follow(program.start, match.start, now);
        for (size_t at = match.start; at < match.end; ++at)
        {
            uint8_t byte = static_cast<uint8_t>(text[at]);
            later.clear();
            for (size_t i = 0; i < now.places.size(); ++i)
            {
                const Instruction& instruction = program.code[now.places[i]];
                if (instruction.kind == Instruction::Kind::Match)
                {
                    break; // a shorter match, which is preferred to the others
                }
                if (byte >= instruction.low && byte <= instruction.high)
                {
                    std::ranges::copy(std::span(now.marks).subspan(i * markCount, markCount), marks.begin());
                    follow(instruction.next, at + 1, later);
                }
            }
            std::swap(now, later);
        }
        for (size_t i = 0; i < now.places.size(); ++i)
        {
            if (program.code[now.places[i]].kind == Instruction::Kind::Match)
            {
                auto first = now.marks.begin() + static_cast<std::ptrdiff_t>(i * markCount);
                return {first, first + static_cast<std::ptrdiff_t>(markCount)};
            }
        }
        return std::vector<size_t>(markCount, unset);
    }

private:
    struct Threads // the preferred ones first
    {
        std::vector<uint32_t> places;
        std::vector<size_t> marks; // of each
        void clear()
        {
            places.clear();
            marks.clear();
        }
    };

    Beside beside(size_t offset) const // SIZE_MAX: before the text
    {
        return offset < text.size() ? regex::besideOf(static_cast<uint8_t>(text[offset])) : Beside::Nothing;
    }

    // Goes on from an instruction to those that take a byte.
    void follow(uint32_t from, size_t offset, Threads& out)
    {
        stack.assign(1, {from, false, 0});
        while (!stack.empty())
        {
            Step step = stack.back();
            stack.pop_back();
            if (step.isRestoring)
            {
                marks[step.place] = step.mark;
                continue;
            }
            if (std::exchange(visited[step.place], offset) == offset)
            {
                continue;
            }
            const Instruction& instruction = program.code[step.place];
            switch (instruction.kind)
            {
            case Instruction::Kind::Byte:
            case Instruction::Kind::Match:
                out.places.push_back(step.place);
                out.marks.insert(out.marks.end(), marks.begin(), marks.end());
                break;
            case Instruction::Kind::Split:
                stack.push_back({instruction.other, false, 0});
                stack.push_back({instruction.next, false, 0});
                break;
            case Instruction::Kind::Mark:
                stack.push_back({instruction.other, true, marks[instruction.other]});
                marks[instruction.other] = offset;
                stack.push_back({instruction.next, false, 0});
                break;
            case Instruction::Kind::Check:
                if (regex::holds(instruction.check, beside(offset - 1), beside(offset)))
                {
                    stack.push_back({instruction.next, false, 0});
                }
                break;
            }
        }
    }

    const Program& program;
    std::string_view text;
    size_t markCount;
    std::vector<size_t> visited; // at which offset each instruction was
    std::vector<size_t> marks;
    struct Step
    {
        uint32_t place; // an instruction, or a mark that's to be as before
        bool isRestoring;
        size_t mark;
    };
    std::vector<Step> stack;
};

} // namespace

std::vector<std::optional<RegexMatch>> Regex::groups(std::string_view text, RegexMatch match) const
{
    std::vector<size_t> marks = GroupFinder(programs->forward, programs->groups, text).run(match);
    std::vector<std::optional<RegexMatch>> all = {match};
    for (size_t i = 2; i < marks.size(); i += 2)
    {
        bool isSet = marks[i] != unset && marks[i + 1] != unset;
        all.push_back(isSet ? std::optional(RegexMatch{marks[i], marks[i + 1]}) : std::nullopt);
    }
    return all;
}

// --- Finding ----------------------------------------------------------------------

namespace {

constexpr size_t mostAtOnce = 64 * 1024; // bytes, before it looks whether it's cancelled

Beside besideAt(const RegexText& text, size_t offset) // SIZE_MAX: before the text
{
    if (offset >= text.size)
    {
        return Beside::Nothing;
    }
    RegexText::Piece piece = text.pieceAt(offset);
    return regex::besideOf(static_cast<uint8_t>(piece.bytes[offset - piece.start]));
}

// Where the match ends that begins first, from `from` on.
std::optional<size_t> findEnd(Table& table, const RegexText& text, size_t from, size_t to,
                              const std::atomic<bool>& cancelled)
{
    std::optional<size_t> end;
    Table::State state = table.startState(besideAt(text, from - 1));
    for (size_t at = from; at < to;)
    {
        if (cancelled)
        {
            return std::nullopt;
        }
        RegexText::Piece piece = text.pieceAt(at);
        const uint8_t* bytes = reinterpret_cast<const uint8_t*>(piece.bytes.data());
        size_t stop = std::min({to, piece.start + piece.bytes.size(), at + mostAtOnce});
        while (at < stop)
        {
            Table::State next = table.peek(state, bytes[at - piece.start]);
            if (!table.isPlain(next))
            {
                next = table.next(state, bytes[at - piece.start]);
                if (next & Table::matched)
                {
                    end = at;
                    next &= ~Table::matched;
                }
                if (next == Table::dead)
                {
                    return end;
                }
            }
            state = next;
            ++at;
        }
    }
    // Whether it matches up to the end shows with what's after that.
    Table::State last = Table::dead;
    if (to < text.size)
    {
        RegexText::Piece piece = text.pieceAt(to);
        last = table.next(state, static_cast<uint8_t>(piece.bytes[to - piece.start]));
    }
    else
    {
        last = table.nextAtEnd(state);
    }
    return last & Table::matched ? std::optional(to) : end;
}

// Where the longest match begins that ends at `end`, but not before `from`.
size_t findStart(Table& table, const RegexText& text, size_t from, size_t end)
{
    size_t start = end;
    Table::State state = table.startState(besideAt(text, end));
    for (size_t at = end; at > from;)
    {
        RegexText::Piece piece = text.pieceAt(at - 1);
        const uint8_t* bytes = reinterpret_cast<const uint8_t*>(piece.bytes.data());
        size_t stop = std::max(from, piece.start);
        for (; at > stop; --at)
        {
            state = table.next(state, bytes[at - 1 - piece.start]);
            if (state & Table::matched)
            {
                start = at;
                state &= ~Table::matched;
            }
            if (state == Table::dead)
            {
                return start;
            }
        }
    }
    Table::State last = Table::dead;
    if (from > 0)
    {
        RegexText::Piece piece = text.pieceAt(from - 1);
        last = table.next(state, static_cast<uint8_t>(piece.bytes[from - 1 - piece.start]));
    }
    else
    {
        last = table.nextAtEnd(state);
    }
    return last & Table::matched ? from : start;
}

} // namespace

struct RegexSearch::Tables
{
    std::shared_ptr<const regex::Programs> programs; // which the tables refer to
    Table forward;
    Table backward;
};

RegexSearch::RegexSearch(const Regex& regex)
    : tables(new Tables{regex.programs, Table(regex.programs->forward), Table(regex.programs->backward)})
{
}
RegexSearch::~RegexSearch() = default;
RegexSearch::RegexSearch(RegexSearch&&) noexcept = default;
RegexSearch& RegexSearch::operator=(RegexSearch&&) noexcept = default;

std::optional<RegexMatch> RegexSearch::find(const RegexText& text, size_t from, size_t to,
                                            const std::atomic<bool>& cancelled)
{
    std::optional<size_t> end = findEnd(tables->forward, text, from, to, cancelled);
    if (!end)
    {
        return std::nullopt;
    }
    return RegexMatch{findStart(tables->backward, text, from, *end), *end};
}

// --- Several patterns -------------------------------------------------------------

struct RegexSet::Compiled
{
    Program program;
    Table table;
    explicit Compiled(Program any) : program(std::move(any)), table(program)
    {
    }
};

RegexSet::RegexSet(std::span<const Regex> patterns)
{
    std::vector<const Program*> programs;
    for (const Regex& pattern : patterns)
    {
        programs.push_back(&pattern.programs->forward);
    }
    compiled = std::make_unique<Compiled>(regex::anyOf(programs));
    for (size_t byte = 0; byte < 256; ++byte)
    {
        for (size_t behind = 0; behind < regex::besideCount && !canStart[byte]; ++behind)
        {
            Table::State state = compiled->table.startState(static_cast<Beside>(behind));
            canStart[byte] = compiled->table.next(state, static_cast<uint8_t>(byte)) != Table::dead;
        }
    }
}
RegexSet::~RegexSet() = default;
RegexSet::RegexSet(RegexSet&&) noexcept = default;
RegexSet& RegexSet::operator=(RegexSet&&) noexcept = default;

std::optional<RegexSet::Match> RegexSet::matchAt(std::string_view text, size_t offset)
{
    Table& table = compiled->table;
    std::optional<Match> found;
    Table::State state =
        table.startState(offset > 0 ? regex::besideOf(static_cast<uint8_t>(text[offset - 1])) : Beside::Nothing);
    for (size_t at = offset; at <= text.size(); ++at)
    {
        state = at < text.size() ? table.next(state, static_cast<uint8_t>(text[at])) : table.nextAtEnd(state);
        if (state & Table::matched)
        {
            found = {Table::patternOf(state), at};
            state = Table::without(state);
        }
        if (state == Table::dead)
        {
            break;
        }
    }
    return found;
}

std::string regexEscaped(std::string_view text)
{
    std::string escaped;
    for (char c : text)
    {
        if (std::string_view("\\^$.|?*+()[]{}").contains(c))
        {
            escaped += '\\';
        }
        escaped += c;
    }
    return escaped;
}

} // namespace osmium
