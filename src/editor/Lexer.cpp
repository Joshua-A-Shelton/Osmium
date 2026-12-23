#include "editor/Lexer.h"

#include <algorithm>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <tuple>
#include <utility>

namespace osmium::editor {

namespace {

constexpr uint32_t deepest = 200;  // states in each other; it stays in the last one
constexpr size_t mostWithoutText = 20; // rules in a row that match nothing, but change the state

// What ends the state that this match leads to.
std::string endTextFor(const LanguageState& state, const LanguageRule& rule, std::string_view line, RegexMatch match)
{
    size_t dollar = state.end.find('$');
    if (dollar == std::string::npos)
    {
        return state.end;
    }
    std::vector<std::optional<RegexMatch>> groups = rule.match.groups(line, match);
    std::string text;
    for (size_t i = 0; i < state.end.size(); ++i)
    {
        bool isGroup = state.end[i] == '$' && i + 1 < state.end.size() && state.end[i + 1] >= '0' && state.end[i + 1] <= '9';
        if (!isGroup)
        {
            text += state.end[i];
            continue;
        }
        size_t number = static_cast<size_t>(state.end[++i] - '0');
        if (number < groups.size() && groups[number])
        {
            text += line.substr(groups[number]->start, groups[number]->end - groups[number]->start);
        }
    }
    return text;
}

} // namespace

// Each number is a state of the language on top of another number, which is
// where its end leads. Several threads use them.
class LexerStates
{
public:
    struct Top
    {
        Lexer::State below = Lexer::start;
        uint32_t state = 0;    // the language's
        std::string_view end;  // text that ends it, or empty
    };

    LexerStates()
    {
        list.push_back({});
        depths.push_back(0);
    }

    Top top(Lexer::State number)
    {
        std::lock_guard lock(mutex);
        return list[number];
    }

    Lexer::State push(Lexer::State below, size_t state, std::string end)
    {
        std::lock_guard lock(mutex);
        // A set's strings stay where they are, so views of them stay valid.
        auto entry = std::tuple(below, static_cast<uint32_t>(state), std::string_view(*ends.insert(std::move(end)).first));
        if (auto known = numbers.find(entry); known != numbers.end())
        {
            return known->second;
        }
        if (depths[below] >= deepest || list.size() >= Lexer::mostStates - 1)
        {
            return below;
        }
        Lexer::State number = static_cast<Lexer::State>(list.size());
        list.push_back({below, static_cast<uint32_t>(state), std::get<2>(entry)});
        depths.push_back(depths[below] + 1);
        numbers.emplace(entry, number);
        return number;
    }

private:
    std::mutex mutex;
    std::vector<Top> list;
    std::vector<uint32_t> depths;
    std::set<std::string> ends;
    std::map<std::tuple<Lexer::State, uint32_t, std::string_view>, Lexer::State> numbers;
};

Lexer::Lexer(std::shared_ptr<const Language> lexedLanguage)
    : Lexer(std::move(lexedLanguage), std::make_shared<LexerStates>())
{
}

Lexer::Lexer(std::shared_ptr<const Language> lexedLanguage, std::shared_ptr<LexerStates> shared)
    : language(std::move(lexedLanguage)), states(std::move(shared))
{
    for (const LanguageState& state : language->states)
    {
        std::vector<Regex> patterns;
        for (const std::shared_ptr<const LanguageRule>& rule : state.rules)
        {
            patterns.push_back(rule->match);
            if (!rule->before.empty() && !before.contains(rule.get()))
            {
                before.emplace(rule.get(), RegexSet(rule->before));
            }
        }
        patterns.empty() ? rules.emplace_back() : rules.emplace_back(RegexSet(patterns));
    }
}

Lexer::~Lexer() = default;

std::shared_ptr<Lexer> Lexer::another() const
{
    return std::shared_ptr<Lexer>(new Lexer(language, states));
}

TextKind Lexer::kindOf(const LanguageRule& rule, std::string_view line, size_t from, size_t to, TextKind usual)
{
    if (!rule.words.empty())
    {
        if (auto word = rule.words.find(line.substr(from, to - from)); word != rule.words.end())
        {
            return word->second;
        }
    }
    if (!rule.before.empty())
    {
        if (std::optional<RegexSet::Match> next = before.at(&rule).matchAt(line, to))
        {
            return rule.beforeColors[next->pattern];
        }
    }
    return rule.color.value_or(usual);
}

Lexer::State Lexer::read(std::string_view line, State state, std::vector<Token>* tokens)
{
    line.remove_suffix(line.ends_with('\r') ? 1 : 0);
    line = line.substr(0, longestLine);
    auto add = [&](size_t end, TextKind kind) {
        if (tokens && !tokens->empty() && tokens->back().kind == kind)
        {
            tokens->back().end = end;
        }
        else if (tokens)
        {
            tokens->push_back({end, kind});
        }
    };

    LexerStates::Top top = states->top(state);
    bool continues = false;
    size_t withoutText = 0;
    for (size_t at = 0; at < line.size();)
    {
        const LanguageState& here = language->states[top.state];
        std::optional<RegexSet>& set = rules[top.state];
        continues = false;
        if (!top.end.empty() && line.substr(at).starts_with(top.end))
        {
            at += top.end.size();
            add(at, here.color);
            withoutText = 0;
            state = top.below;
            top = states->top(state);
            continue;
        }
        std::optional<RegexSet::Match> match = set ? set->matchAt(line, at) : std::nullopt;
        const LanguageRule* rule = match ? here.rules[match->pattern].get() : nullptr;
        bool counts = rule && (match->end > at || ((rule->pop || rule->push) && ++withoutText <= mostWithoutText));
        if (!counts)
        {
            // On to where the next thing can begin.
            auto canBegin = [&](char c) {
                return (set && !set->neverAt(static_cast<uint8_t>(c))) || (!top.end.empty() && c == top.end[0]);
            };
            at = static_cast<size_t>(std::find_if(line.begin() + static_cast<std::ptrdiff_t>(at) + 1, line.end(), canBegin) -
                                     line.begin());
            add(at, here.color);
            withoutText = 0;
            continue;
        }
        if (match->end > at)
        {
            add(match->end, kindOf(*rule, line, at, match->end, here.color));
            withoutText = 0;
        }
        continues = rule->continues && match->end == line.size();
        State below = rule->pop ? top.below : state;
        state = rule->push ? states->push(below, *rule->push,
                                          endTextFor(language->states[*rule->push], *rule, line, {at, match->end}))
                           : below;
        if (rule->pop || rule->push)
        {
            top = states->top(state);
        }
        at = match->end;
    }
    while (!continues && language->states[top.state].endsWithLine) // "main" never does
    {
        state = top.below;
        top = states->top(state);
    }
    return state;
}

} // namespace osmium::editor
