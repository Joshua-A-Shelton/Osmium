#pragma once

// Keyboard shortcuts (spec §10.2): which keys run which command, where.
//
// A shortcut is one keystroke ("Ctrl+S") or several in a row ("Ctrl+K
// Ctrl+S"). It can be limited to a context: the name a widget gives itself
// (Widget::keyContext), such as "editor". It then applies while the focus
// is in that widget.
//
// When several bindings match the keys pressed so far:
// 1. the user's beat the built-in ones;
// 2. then the context nearest the focus wins, and none at all comes last;
// 3. then the one added last wins.

#include "core/Json.h"
#include "platform/Event.h"

#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace osmium::ui {

struct KeyStroke
{
    platform::Key key = platform::Key::Unknown;
    platform::Modifiers modifiers;
    bool operator==(const KeyStroke&) const = default;
};

// "Ctrl+Shift+S", in any case and order of modifiers. Nothing if it isn't
// a keystroke.
std::optional<KeyStroke> parseKeyStroke(std::string_view text);
// Keystrokes separated by spaces: "Ctrl+K Ctrl+S".
std::optional<std::vector<KeyStroke>> parseKeys(std::string_view text);
std::string keysText(std::span<const KeyStroke> keys);

struct KeyBinding
{
    std::vector<KeyStroke> keys;
    std::string context; // empty: everywhere
    std::string command;
    bool fromUser = false;
};

class Keymap
{
public:
    void add(KeyBinding binding);
    // Removes bindings of exactly these keys: in one context, or with an
    // empty one, in all of them.
    void remove(std::span<const KeyStroke> keys, std::string_view context);

    std::span<const KeyBinding> bindings() const
    {
        return list;
    }

    // The binding that counts for these keystrokes, given the contexts
    // around the focus (nearest first), or null. If its keys are longer
    // than `pressed`, it's waiting for the rest.
    const KeyBinding* find(std::span<const KeyStroke> pressed, std::span<const std::string_view> contexts) const;
    // One that these keys would get in the way of, or that would be in the way
    // of them: the same keys, or the first of them, where both may apply. Null
    // if there's none. Contexts can be inside of others (a text field in a
    // panel), so only two that never are count as apart.
    const KeyBinding* conflict(std::span<const KeyStroke> keys, std::string_view context) const;
    // The shortcut that runs a command, given the contexts: to show beside
    // it. One of the user's if there is one. Empty if no keys lead to it.
    std::span<const KeyStroke> keysFor(std::string_view command, std::span<const std::string_view> contexts) const;

private:
    std::vector<KeyBinding> list;
};

// Follows the keys as they're pressed, through shortcuts of several.
class KeySequence
{
public:
    enum class Result
    {
        None,      // not a shortcut: the key is free for other uses
        Waiting,   // the start of one; pressed() is what there is so far
        Command,   // `command` is to be run
        Abandoned, // the last key doesn't go on from the others; it's used up
    };
    struct Outcome
    {
        Result result = Result::None;
        std::string command;
        std::vector<KeyStroke> keys; // all that were pressed for it
    };

    // For each KeyDown event.
    Outcome press(const platform::Event& event, const Keymap& keymap, std::span<const std::string_view> contexts);
    // Forgets a sequence that's under way (the user clicked elsewhere).
    void reset()
    {
        pressedKeys.clear();
    }
    bool waiting() const
    {
        return !pressedKeys.empty();
    }

private:
    std::vector<KeyStroke> pressedKeys;
};

// Adds the user's bindings from a key file (JSON with comments):
//
//   [
//       { "keys": "Ctrl+K Ctrl+C", "command": "edit.copy", "context": "editor" },
//       { "keys": "Ctrl+Y", "command": null }, // removes a built-in one
//   ]
//
// Entries with a mistake are skipped, and each gives a message that starts
// with its line.
std::vector<std::string> readKeyFile(const Json& file, Keymap& keymap,
                                     const std::function<bool(std::string_view)>& isCommand,
                                     const std::function<bool(std::string_view)>& isContext);

} // namespace osmium::ui
