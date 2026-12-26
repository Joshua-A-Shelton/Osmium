#include "ui/Keymap.h"

#include <algorithm>
#include <cctype>
#include <format>
#include <tuple>
#include <utility>

namespace osmium::ui {

using platform::Key;

namespace {

struct KeyName
{
    Key key;
    std::string_view name;
};
// Letters, digits and function keys are worked out instead.
constexpr KeyName keyNames[] = {
    {Key::Escape, "Escape"},   {Key::Enter, "Enter"},       {Key::Tab, "Tab"},
    {Key::Backspace, "Backspace"}, {Key::Delete, "Delete"}, {Key::Insert, "Insert"},
    {Key::Space, "Space"},     {Key::Left, "Left"},         {Key::Right, "Right"},
    {Key::Up, "Up"},           {Key::Down, "Down"},         {Key::Home, "Home"},
    {Key::End, "End"},         {Key::PageUp, "PageUp"},     {Key::PageDown, "PageDown"},
    {Key::Minus, "-"},         {Key::Equals, "="},          {Key::LeftBracket, "["},
    {Key::RightBracket, "]"},  {Key::Semicolon, ";"},       {Key::Apostrophe, "'"},
    {Key::Comma, ","},         {Key::Period, "."},          {Key::Slash, "/"},
    {Key::Backslash, "\\"},    {Key::Grave, "`"},
};

Key keyAt(Key first, int offset)
{
    return static_cast<Key>(static_cast<int>(first) + offset);
}
// How far `key` is into a run of keys, or -1 if it's outside.
int offsetIn(Key first, Key last, Key key)
{
    return key >= first && key <= last ? static_cast<int>(key) - static_cast<int>(first) : -1;
}

bool sameText(std::string_view a, std::string_view b)
{
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](unsigned char x, unsigned char y) {
        return std::tolower(x) == std::tolower(y);
    });
}

Key keyNamed(std::string_view name)
{
    for (const KeyName& entry : keyNames)
    {
        if (sameText(entry.name, name))
        {
            return entry.key;
        }
    }
    for (int i = 0; i < 12; ++i)
    {
        if (sameText(name, std::format("F{}", i + 1)))
        {
            return keyAt(Key::F1, i);
        }
    }
    if (name.size() == 1)
    {
        unsigned char c = static_cast<unsigned char>(name[0]);
        if (std::isalpha(c))
        {
            return keyAt(Key::A, std::toupper(c) - 'A');
        }
        if (std::isdigit(c))
        {
            return keyAt(Key::Digit0, c - '0');
        }
    }
    return Key::Unknown;
}

std::string nameOf(Key key)
{
    if (int letter = offsetIn(Key::A, Key::Z, key); letter >= 0)
    {
        return std::string(1, static_cast<char>('A' + letter));
    }
    if (int digit = offsetIn(Key::Digit0, Key::Digit9, key); digit >= 0)
    {
        return std::string(1, static_cast<char>('0' + digit));
    }
    if (int function = offsetIn(Key::F1, Key::F12, key); function >= 0)
    {
        return std::format("F{}", function + 1);
    }
    for (const KeyName& entry : keyNames)
    {
        if (entry.key == key)
        {
            return std::string(entry.name);
        }
    }
    return "?";
}

} // namespace

// --- Keystrokes as text ---------------------------------------------------------

std::optional<KeyStroke> parseKeyStroke(std::string_view text)
{
    KeyStroke stroke;
    while (true)
    {
        size_t plus = text.find('+');
        if (plus == std::string_view::npos)
        {
            stroke.key = keyNamed(text);
            return stroke.key != Key::Unknown ? std::optional(stroke) : std::nullopt;
        }
        std::string_view name = text.substr(0, plus);
        bool* modifier = sameText(name, "Ctrl")    ? &stroke.modifiers.ctrl
                         : sameText(name, "Shift") ? &stroke.modifiers.shift
                         : sameText(name, "Alt")   ? &stroke.modifiers.alt
                         : sameText(name, "Super") ? &stroke.modifiers.super
                                                   : nullptr;
        if (!modifier || *modifier)
        {
            return std::nullopt; // not a modifier, or given twice
        }
        *modifier = true;
        text.remove_prefix(plus + 1);
    }
}

std::optional<std::vector<KeyStroke>> parseKeys(std::string_view text)
{
    std::vector<KeyStroke> keys;
    while (true)
    {
        size_t start = text.find_first_not_of(' ');
        if (start == std::string_view::npos)
        {
            return keys.empty() ? std::nullopt : std::optional(std::move(keys));
        }
        text.remove_prefix(start);
        size_t end = std::min(text.find(' '), text.size());
        std::optional<KeyStroke> stroke = parseKeyStroke(text.substr(0, end));
        if (!stroke)
        {
            return std::nullopt;
        }
        keys.push_back(*stroke);
        text.remove_prefix(end);
    }
}

std::string keysText(std::span<const KeyStroke> keys)
{
    std::string text;
    for (const KeyStroke& stroke : keys)
    {
        text += text.empty() ? "" : " ";
        text += stroke.modifiers.ctrl ? "Ctrl+" : "";
        text += stroke.modifiers.alt ? "Alt+" : "";
        text += stroke.modifiers.shift ? "Shift+" : "";
        text += stroke.modifiers.super ? "Super+" : "";
        text += nameOf(stroke.key);
    }
    return text;
}

// --- Keymap -----------------------------------------------------------------------

void Keymap::add(KeyBinding binding)
{
    list.push_back(std::move(binding));
}

void Keymap::remove(std::span<const KeyStroke> keys, std::string_view context)
{
    std::erase_if(list, [&](const KeyBinding& binding) {
        return std::ranges::equal(binding.keys, keys) && (context.empty() || binding.context == context);
    });
}

const KeyBinding* Keymap::find(std::span<const KeyStroke> pressed, std::span<const std::string_view> contexts) const
{
    const KeyBinding* best = nullptr;
    std::pair<bool, size_t> bestRank;
    for (const KeyBinding& binding : list)
    {
        if (binding.keys.size() < pressed.size() ||
            !std::equal(pressed.begin(), pressed.end(), binding.keys.begin()))
        {
            continue;
        }
        size_t nearness = 0; // everywhere
        if (!binding.context.empty())
        {
            auto found = std::find(contexts.begin(), contexts.end(), binding.context);
            if (found == contexts.end())
            {
                continue;
            }
            nearness = static_cast<size_t>(contexts.end() - found);
        }
        std::pair<bool, size_t> rank(binding.fromUser, nearness);
        if (!best || rank >= bestRank) // equal: the later one
        {
            best = &binding;
            bestRank = rank;
        }
    }
    return best;
}

const KeyBinding* Keymap::conflict(std::span<const KeyStroke> keys, std::string_view context) const
{
    auto mayMeet = [&](std::string_view other) {
        return context.empty() || other.empty() || context == other || context == "field" || other == "field";
    };
    auto found = std::ranges::find_if(list, [&](const KeyBinding& binding) {
        size_t common = std::min(binding.keys.size(), keys.size());
        return mayMeet(binding.context) && std::ranges::equal(std::span(binding.keys).first(common), keys.first(common));
    });
    return found != list.end() ? &*found : nullptr;
}

std::span<const KeyStroke> Keymap::keysFor(std::string_view command, std::span<const std::string_view> contexts) const
{
    // Pressing the keys must really get there: another binding may count
    // for them, or for the first few.
    auto works = [&](const KeyBinding& binding) {
        std::span<const KeyStroke> keys = binding.keys;
        for (size_t pressed = 1; pressed < keys.size(); ++pressed)
        {
            const KeyBinding* found = find(keys.first(pressed), contexts);
            if (!found || found->keys.size() == pressed)
            {
                return false;
            }
        }
        return find(keys, contexts) == &binding;
    };
    const KeyBinding* best = nullptr;
    for (const KeyBinding& binding : list)
    {
        if (binding.command == command && (!best || (binding.fromUser && !best->fromUser)) && works(binding))
        {
            best = &binding;
        }
    }
    return best ? std::span<const KeyStroke>(best->keys) : std::span<const KeyStroke>();
}

// --- KeySequence --------------------------------------------------------------------

KeySequence::Outcome KeySequence::press(const platform::Event& event, const Keymap& keymap,
                                        std::span<const std::string_view> contexts)
{
    if (event.key == Key::Unknown)
    {
        return {}; // Ctrl itself going down, on the way to the next keystroke
    }
    if (waiting() && event.repeat)
    {
        return {Result::Waiting, {}, pressedKeys}; // the last one is still held
    }
    pressedKeys.push_back({event.key, event.modifiers});
    const KeyBinding* binding = keymap.find(pressedKeys, contexts);
    if (binding && binding->keys.size() > pressedKeys.size())
    {
        return {Result::Waiting, {}, pressedKeys};
    }
    std::vector<KeyStroke> keys = std::exchange(pressedKeys, {});
    if (binding)
    {
        return {Result::Command, binding->command, std::move(keys)};
    }
    return {keys.size() > 1 ? Result::Abandoned : Result::None, {}, std::move(keys)};
}

// --- The key file -------------------------------------------------------------------

std::vector<std::string> readKeyFile(const Json& file, Keymap& keymap,
                                     const std::function<bool(std::string_view)>& isCommand,
                                     const std::function<bool(std::string_view)>& isContext)
{
    const Json::Array* entries = file.array();
    if (!entries)
    {
        return {std::format("line {}: expected a list, in [ ]", file.line())};
    }

    std::vector<std::string> problems;
    for (const Json& entry : *entries)
    {
        auto problem = [&](std::string what) {
            problems.push_back(std::format("line {}: {}", entry.line(), what));
        };
        if (!entry.object())
        {
            problem("expected a binding, in { }");
            continue;
        }
        auto unknown = std::ranges::find_if(*entry.object(), [](const Json::Member& member) {
            return member.first != "keys" && member.first != "command" && member.first != "context";
        });
        if (unknown != entry.object()->end())
        {
            problem(std::format("unknown setting \"{}\"", unknown->first));
            continue;
        }

        const Json* keysValue = entry.find("keys");
        if (!keysValue || !keysValue->string())
        {
            problem("\"keys\" is missing, or isn't text");
            continue;
        }
        std::optional<std::vector<KeyStroke>> keys = parseKeys(*keysValue->string());
        if (!keys)
        {
            problem(std::format("\"{}\" isn't a shortcut", *keysValue->string()));
            continue;
        }

        std::string context;
        if (const Json* value = entry.find("context"))
        {
            if (!value->string() || !isContext(*value->string()))
            {
                problem(value->string() ? std::format("unknown context \"{}\"", *value->string())
                                        : "\"context\" isn't text");
                continue;
            }
            context = *value->string();
        }

        const Json* command = entry.find("command");
        if (command && command->isNull())
        {
            keymap.remove(*keys, context);
        }
        else if (!command || !command->string())
        {
            problem("\"command\" is missing, or isn't text");
        }
        else if (!isCommand(*command->string()))
        {
            problem(std::format("unknown command \"{}\"", *command->string()));
        }
        else
        {
            keymap.add({std::move(*keys), std::move(context), *command->string(), true});
        }
    }
    return problems;
}

} // namespace osmium::ui
