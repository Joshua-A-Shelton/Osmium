#include "editor/Language.h"

#include <algorithm>
#include <cctype>
#include <format>
#include <map>

namespace osmium::editor {

namespace {

struct KindName
{
    std::string_view name;
    TextKind kind;
};
constexpr KindName kindNames[] = {
    {"text", TextKind::Plain},     {"comment", TextKind::Comment},   {"keyword", TextKind::Keyword},
    {"type", TextKind::Type},      {"function", TextKind::Function}, {"string", TextKind::String},
    {"escape", TextKind::Escape},  {"number", TextKind::Number},     {"directive", TextKind::Directive},
};

class LanguageReader
{
public:
    explicit LanguageReader(Language& result) : language(result)
    {
    }

    std::vector<std::string> read(const Json& file)
    {
        if (!file.object())
        {
            add(file, "expected a language, in { }");
            return std::move(problems);
        }
        for (const auto& [name, value] : *file.object())
        {
            if (name == "files")
            {
                readFiles(value);
            }
            else if (name == "comment")
            {
                readComment(value);
            }
            else if (name == "pairs")
            {
                readPairs(value);
            }
            else if (name == "server")
            {
                readServer(value);
            }
            else if (name != "states")
            {
                add(value, std::format("there's nothing called \"{}\" in a language", name));
            }
        }
        const Json* states = file.find("states");
        if (!states || !states->object() || !states->find("main"))
        {
            add(states ? *states : file, "\"states\" must have a state called \"main\"");
            language.states.assign(1, {});
            return std::move(problems);
        }
        // All names first, as any may lead to any other.
        stateNumbers["main"] = 0;
        for (const auto& [name, value] : *states->object())
        {
            stateNumbers.emplace(name, stateNumbers.size());
        }
        language.states.resize(stateNumbers.size());
        for (const auto& [name, value] : *states->object())
        {
            stateFiles[name] = &value; // the last counts, as in Json::find()
        }
        for (const auto& [name, value] : stateFiles)
        {
            readState(name, *value, language.states[stateNumbers[name]]);
        }
        return std::move(problems);
    }

private:
    void add(const Json& where, std::string_view problem)
    {
        problems.push_back(std::format("line {}: {}", where.line(), problem));
    }

    void readFiles(const Json& value)
    {
        for (const Json& pattern : value.array() ? *value.array() : Json::Array())
        {
            pattern.string() ? language.files.push_back(*pattern.string())
                             : add(pattern, "a pattern for file names must be text, such as \"*.cpp\"");
        }
        if (!value.array())
        {
            add(value, "\"files\" must be a list, such as [\"*.cpp\"]");
        }
    }

    void readComment(const Json& value)
    {
        const Json* line = value.find("line");
        const Json* block = value.find("block");
        auto isMark = [](const Json& mark) { return mark.string() && !mark.string()->empty(); };
        bool isRight = value.object() && value.object()->size() == size_t(line != nullptr) + size_t(block != nullptr) &&
                       (!line || isMark(*line)) &&
                       (!block || (block->array() && block->array()->size() == 2 && std::ranges::all_of(*block->array(), isMark)));
        if (!isRight)
        {
            add(value, R"("comment" must be such as { "line": "//", "block": ["/*", "*/"] })");
            return;
        }
        language.lineComment = line ? *line->string() : "";
        language.blockCommentStart = block ? *block->array()->front().string() : "";
        language.blockCommentEnd = block ? *block->array()->back().string() : "";
    }

    void readServer(const Json& value)
    {
        const Json* command = value.find("command");
        const Json* arguments = value.find("args");
        bool isRight = command && command->string() && !command->string()->empty() &&
                       (!arguments || (arguments->array() && std::ranges::all_of(*arguments->array(), [](const Json& a) {
                                           return a.string() != nullptr;
                                       })));
        if (!isRight)
        {
            if (!value.isNull()) // which is for none
            {
                add(value, R"("server" must be such as { "command": "clangd", "args": ["--background-index"] }, or null)");
            }
            return;
        }
        language.server = {*command->string(), {}};
        for (const Json& argument : arguments ? *arguments->array() : Json::Array())
        {
            language.server->arguments.push_back(*argument.string());
        }
    }

    void readPairs(const Json& value)
    {
        if (!value.array())
        {
            add(value, "\"pairs\" must be a list, such as [\"()\", \"[]\"]");
            return;
        }
        for (const Json& pair : *value.array())
        {
            bool isRight = pair.string() && pair.string()->size() == 2 &&
                           std::ranges::all_of(*pair.string(), [](char c) { return c > ' ' && c < 0x7F; });
            isRight ? language.pairs.push_back({pair.string()->front(), pair.string()->back()})
                    : add(pair, "a pair must be two characters, such as \"()\"");
        }
    }

    std::optional<TextKind> kindOf(const Json& where, std::string_view name)
    {
        auto found = std::ranges::find(kindNames, name, &KindName::name);
        if (found == std::end(kindNames))
        {
            add(where, std::format("there's no color for text called \"{}\"", name));
            return std::nullopt;
        }
        return found->kind;
    }
    std::optional<TextKind> readKind(const Json& value)
    {
        return kindOf(value, value.string() ? *value.string() : "");
    }
    bool readSwitch(std::string_view name, const Json& value)
    {
        if (!value.boolean())
        {
            add(value, std::format("\"{}\" must be true or false", name));
        }
        return value.boolean() && *value.boolean();
    }

    void readState(const std::string& stateName, const Json& value, LanguageState& state)
    {
        underWay.assign(1, stateName);
        if (!value.object())
        {
            addRules(value, state);
            return;
        }
        for (const auto& [name, member] : *value.object())
        {
            if (name == "color")
            {
                state.color = readKind(member).value_or(TextKind::Plain);
            }
            else if (name == "end" && member.string() && !member.string()->empty())
            {
                state.end = *member.string();
            }
            else if (name == "end")
            {
                add(member, "\"end\" must be the text that ends the state");
            }
            else if (name == "endsWithLine")
            {
                state.endsWithLine = readSwitch(name, member);
            }
            else if (name == "rules")
            {
                addRules(member, state);
            }
            else
            {
                add(member, std::format("there's nothing called \"{}\" in a state", name));
            }
        }
        if (stateName == "main" && (state.endsWithLine || !state.end.empty()))
        {
            add(value, "the state \"main\" can't end");
            state.endsWithLine = false;
            state.end.clear();
        }
    }

    void addRules(const Json& value, LanguageState& state)
    {
        if (!value.array())
        {
            add(value, "rules must be a list, in [ ]");
            return;
        }
        for (const Json& rule : *value.array())
        {
            if (const Json* included = rule.find("include"))
            {
                include(*included, state);
                continue;
            }
            auto known = rules.find(&rule); // from an include
            if (known == rules.end())
            {
                known = rules.emplace(&rule, readRule(rule)).first;
            }
            if (known->second && state.rules.size() < RegexSet::mostPatterns)
            {
                state.rules.push_back(known->second);
            }
        }
    }

    void include(const Json& value, LanguageState& state)
    {
        std::string name = value.string() ? *value.string() : "";
        auto found = stateFiles.find(name);
        if (found == stateFiles.end())
        {
            add(value, std::format("there's no state called \"{}\"", name));
            return;
        }
        if (std::ranges::contains(underWay, name))
        {
            add(value, std::format("\"{}\" includes itself", name));
            return;
        }
        underWay.push_back(name);
        const Json* theirs = found->second->object() ? found->second->find("rules") : found->second;
        if (theirs)
        {
            addRules(*theirs, state);
        }
        underWay.pop_back();
    }

    std::optional<Regex> readRegex(const Json& where, std::string_view pattern)
    {
        Result<Regex> regex = Regex::compile(pattern, {});
        if (!regex)
        {
            add(where, std::format("\"{}\" isn't valid: {}", pattern, regex.error().message));
            return std::nullopt;
        }
        return std::move(*regex);
    }

    std::shared_ptr<const LanguageRule> readRule(const Json& value)
    {
        const Json* match = value.find("match");
        if (!match || !match->string())
        {
            add(value, "a rule needs a \"match\", or an \"include\"");
            return nullptr;
        }
        std::optional<Regex> regex = readRegex(*match, *match->string());
        if (!regex)
        {
            return nullptr;
        }
        auto rule = std::make_shared<LanguageRule>(LanguageRule{.match = std::move(*regex)});
        for (const auto& [name, member] : *value.object())
        {
            if (name == "color")
            {
                rule->color = readKind(member);
            }
            else if (name == "words" && member.object())
            {
                readWords(member, *rule);
            }
            else if (name == "before" && member.object())
            {
                for (const auto& [pattern, color] : *member.object())
                {
                    std::optional<Regex> next = readRegex(color, pattern);
                    std::optional<TextKind> kind = readKind(color);
                    if (next && kind)
                    {
                        rule->before.push_back(std::move(*next));
                        rule->beforeColors.push_back(*kind);
                    }
                }
            }
            else if (name == "words" || name == "before")
            {
                add(member, std::format("\"{}\" must be a list of colors, in {{ }}", name));
            }
            else if (name == "pop")
            {
                rule->pop = readSwitch(name, member);
            }
            else if (name == "push")
            {
                auto state = stateNumbers.find(member.string() ? *member.string() : "");
                state != stateNumbers.end() ? void(rule->push = state->second)
                                            : add(member, "\"push\" must be the name of a state");
            }
            else if (name == "continues")
            {
                rule->continues = readSwitch(name, member);
            }
            else if (name != "match")
            {
                add(member, std::format("there's nothing called \"{}\" in a rule", name));
            }
        }
        return rule;
    }

    void readWords(const Json& value, LanguageRule& rule)
    {
        for (const auto& [name, words] : *value.object())
        {
            std::optional<TextKind> kind = kindOf(words, name);
            bool isList = words.array() && std::ranges::all_of(*words.array(), [](const Json& w) { return w.string(); });
            if (!isList)
            {
                add(words, std::format("\"{}\" must be a list of words, in [ ]", name));
            }
            else if (kind)
            {
                for (const Json& word : *words.array())
                {
                    rule.words.emplace(*word.string(), *kind);
                }
            }
        }
    }

    Language& language;
    std::vector<std::string> problems;
    std::map<std::string, size_t, std::less<>> stateNumbers;
    std::map<std::string, const Json*, std::less<>> stateFiles;
    std::map<const Json*, std::shared_ptr<const LanguageRule>> rules; // null for one with a mistake
    std::vector<std::string> underWay; // the states whose rules are being added, each included by the one before
};

} // namespace

std::vector<std::string> readLanguage(const Json& file, Language& language)
{
    return LanguageReader(language).read(file);
}

bool fitsPattern(std::string_view name, std::string_view pattern)
{
    auto lower = [](char c) { return std::tolower(static_cast<unsigned char>(c)); };
    size_t star = std::string_view::npos; // the last one, and what it stands for ends here
    size_t starEnd = 0;
    size_t p = 0;
    for (size_t n = 0; n < name.size();)
    {
        if (p < pattern.size() && pattern[p] == '*')
        {
            star = p++;
            starEnd = n;
        }
        else if (p < pattern.size() && lower(pattern[p]) == lower(name[n]))
        {
            ++p;
            ++n;
        }
        else if (star != std::string_view::npos)
        {
            n = ++starEnd; // one more for the star
            p = star + 1;
        }
        else
        {
            return false;
        }
    }
    return pattern.find_first_not_of('*', p) == std::string_view::npos;
}

} // namespace osmium::editor
