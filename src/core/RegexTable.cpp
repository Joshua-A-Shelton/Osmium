#include "core/RegexTable.h"

#include <algorithm>
#include <span>
#include <utility>

namespace osmium::regex {

namespace {

constexpr size_t mostMemory = 2 * 1024 * 1024; // bytes, about; less than 2^20 cells

uint64_t hashOf(std::span<const uint32_t> list, Beside behind)
{
    uint64_t hash = static_cast<uint64_t>(behind) + 0x9E3779B97F4A7C15;
    for (uint32_t instruction : list)
    {
        hash = (hash ^ instruction) * 0x100000001B3;
        hash ^= hash >> 29;
    }
    return hash;
}

} // namespace

Table::Table(const Program& regexProgram)
    : program(regexProgram), visited(regexProgram.code.size(), 0), listed(regexProgram.code.size(), 0)
{
    using Kind = Instruction::Kind;
    bool usesLines = false;
    bool usesWords = false;
    bool usesCharacters = false;
    std::array<bool, 257> isFirst{}; // of a class
    auto separate = [&](size_t low, size_t high) {
        isFirst[low] = true;
        isFirst[high + 1] = true;
    };
    for (const Instruction& instruction : program.code)
    {
        if (instruction.kind == Kind::Byte && instruction.low <= instruction.high)
        {
            separate(instruction.low, instruction.high);
        }
        else if (instruction.kind == Kind::Check)
        {
            Check check = instruction.check;
            bool isAboutLines = check == Check::LineStart || check == Check::LineEnd;
            usesLines = usesLines || isAboutLines;
            usesCharacters = usesCharacters || check == Check::CharacterStart;
            usesWords = usesWords || (!isAboutLines && check != Check::CharacterStart);
        }
    }

    // What's beside a place only makes a difference if there's a check for it.
    for (size_t i = 0; i < besideCount; ++i)
    {
        Beside beside = static_cast<Beside>(i);
        bool matters = beside == Beside::Nothing     ? usesLines
                       : beside == Beside::Word      ? usesWords
                       : beside == Beside::LaterByte ? usesWords || usesCharacters
                                                     : usesLines || usesCharacters;
        besides[i] = matters ? beside : Beside::Other;
    }
    if (usesLines || usesWords || usesCharacters)
    {
        for (size_t byte = 1; byte < 256; ++byte)
        {
            isFirst[byte] = isFirst[byte] || besideOf(static_cast<uint8_t>(byte)) != besideOf(static_cast<uint8_t>(byte - 1));
        }
    }
    for (size_t byte = 0; byte < 256; ++byte)
    {
        classes += byte > 0 && isFirst[byte] ? 1 : 0;
        classOf[byte] = static_cast<uint8_t>(classes);
    }
    ++classes;
    width = classes + 1;
    clear();
}

void Table::clear()
{
    cells.assign(width, unknown); // state 0 is none, and 1 would be in the same row
    rows.assign(1, {});
    lists.clear();
    byContent.clear();
    starts.fill(unknown);
    ++clears;
}

Table::State Table::startState(Beside behind)
{
    State& known = starts[static_cast<size_t>(besides[static_cast<size_t>(behind)])];
    if (known == unknown)
    {
        list = {program.isBackward ? program.start : program.searchStart};
        State state = stateFor(besides[static_cast<size_t>(behind)]); // which may clear them
        known = state;
    }
    return known;
}

Table::State Table::stateFor(Beside behind)
{
    if (list.empty())
    {
        return dead;
    }
    uint64_t hash = hashOf(list, behind);
    auto [first, last] = byContent.equal_range(hash);
    for (auto it = first; it != last; ++it)
    {
        const Row& row = rows[it->second / width];
        if (row.behind == behind && std::ranges::equal(std::span(lists).subspan(row.start, row.size), list))
        {
            return it->second;
        }
    }
    constexpr size_t forEach = sizeof(Row) + 64; // and what the map takes
    if ((cells.size() + width + lists.size() + list.size()) * sizeof(uint32_t) + rows.size() * forEach > mostMemory)
    {
        clear();
    }
    State state = static_cast<State>(cells.size());
    cells.resize(cells.size() + width, unknown);
    rows.push_back({static_cast<uint32_t>(lists.size()), static_cast<uint32_t>(list.size()), behind});
    lists.insert(lists.end(), list.begin(), list.end());
    byContent.emplace(hash, state);
    return state;
}

// Follows all instructions of the state, now that what's on both sides of
// this place is known, and past the byte.
Table::State Table::work(State state, uint32_t byte)
{
    using Kind = Instruction::Kind;
    const Row row = rows[state / width];
    Beside ahead = byte == atEnd ? Beside::Nothing : besideOf(static_cast<uint8_t>(byte));
    Beside before = program.isBackward ? ahead : row.behind;
    Beside after = program.isBackward ? row.behind : ahead;
    if (++round == 0) // all numbers have been used
    {
        std::ranges::fill(visited, 0);
        std::ranges::fill(listed, 0);
        round = 1;
    }
    list.clear();
    bool isMatch = false;
    uint32_t pattern = 0;
    for (uint32_t i = 0; i < row.size && !(isMatch && !program.isBackward); ++i)
    {
        stack.assign(1, lists[row.start + i]);
        while (!stack.empty())
        {
            uint32_t at = stack.back();
            stack.pop_back();
            if (std::exchange(visited[at], round) == round)
            {
                continue;
            }
            const Instruction& instruction = program.code[at];
            if (instruction.kind == Kind::Match)
            {
                isMatch = true;
                pattern = instruction.other;
                if (!program.isBackward)
                {
                    break; // the pattern prefers this to all that's left
                }
            }
            else if (instruction.kind == Kind::Split)
            {
                stack.push_back(instruction.other);
                stack.push_back(instruction.next);
            }
            else if (instruction.kind == Kind::Mark ||
                     (instruction.kind == Kind::Check && holds(instruction.check, before, after)))
            {
                stack.push_back(instruction.next);
            }
            else if (instruction.kind == Kind::Byte && byte >= instruction.low && byte <= instruction.high &&
                     std::exchange(listed[instruction.next], round) != round)
            {
                list.push_back(instruction.next);
            }
        }
    }
    if (program.isBackward)
    {
        std::ranges::sort(list); // none is preferred, so there are fewer states
    }
    size_t cell = state + (byte == atEnd ? classes : classOf[byte]);
    uint32_t clearsBefore = clears;
    State result = stateFor(byte == atEnd ? Beside::Other : besides[static_cast<size_t>(ahead)]) | (isMatch ? matched | pattern << patternShift : 0);
    if (clears == clearsBefore) // else that cell is gone
    {
        cells[cell] = result;
    }
    return result;
}

} // namespace osmium::regex
