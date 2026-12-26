#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "editor/Commands.h"
#include "ui/Keymap.h"

#include <set>
#include <string>
#include <vector>

using namespace osmium::ui;
using osmium::platform::Event;
using osmium::platform::EventType;
using osmium::platform::Key;
using Contexts = std::vector<std::string_view>;

namespace {

std::vector<KeyStroke> keys(std::string_view text)
{
    auto parsed = parseKeys(text);
    INFO(text);
    REQUIRE(parsed.has_value());
    return *parsed;
}

std::string roundTrip(std::string_view text)
{
    auto parsed = parseKeys(text);
    return parsed ? keysText(*parsed) : "invalid";
}

Event press(std::string_view stroke, bool repeat = false)
{
    Event event{EventType::KeyDown};
    event.key = keys(stroke)[0].key;
    event.modifiers = keys(stroke)[0].modifiers;
    event.repeat = repeat;
    return event;
}

// The command that pressing `text` runs, or "none", "waiting", "abandoned".
std::string runs(const Keymap& keymap, std::string_view text, const Contexts& contexts = {})
{
    KeySequence sequence;
    std::string last;
    for (const KeyStroke& stroke : keys(text))
    {
        KeySequence::Outcome outcome = sequence.press(press(keysText({&stroke, 1})), keymap, contexts);
        switch (outcome.result)
        {
        case KeySequence::Result::None: last = "none"; break;
        case KeySequence::Result::Waiting: last = "waiting"; break;
        case KeySequence::Result::Command: last = outcome.command; break;
        case KeySequence::Result::Abandoned: last = "abandoned"; break;
        }
    }
    return last;
}

std::vector<std::string> read(std::string_view text, Keymap& keymap)
{
    auto json = osmium::Json::parse(text);
    REQUIRE(json.has_value());
    return readKeyFile(
        *json, keymap, [](std::string_view name) { return name.starts_with("do."); },
        [](std::string_view name) { return name == "editor" || name == "list"; });
}

} // namespace

TEST_CASE("keys: written and read back")
{
    CHECK(roundTrip("Ctrl+S") == "Ctrl+S");
    CHECK(roundTrip("shift+ctrl+pageup") == "Ctrl+Shift+PageUp");
    CHECK(roundTrip("  Ctrl+K   f12 ") == "Ctrl+K F12");
    CHECK(roundTrip("Super+Alt+0") == "Alt+Super+0");
    CHECK(roundTrip("Ctrl+-") == "Ctrl+-");
    for (const char* bad : {"", " ", "Ctrl", "Ctrl+", "+S", "Ctrl+Ctrl+S", "Hyper+S", "F13", "F0", "AB", "Ctrl+S+K", "é"})
    {
        INFO(bad);
        CHECK(roundTrip(bad) == "invalid");
    }
    // Every key has a name that leads back to it.
    for (int k = 1; k <= static_cast<int>(Key::Grave); ++k)
    {
        KeyStroke stroke{static_cast<Key>(k), {}};
        std::string name = keysText({&stroke, 1});
        INFO(name);
        CHECK(parseKeyStroke(name) == stroke);
    }
}

TEST_CASE("keys: which binding counts")
{
    Keymap keymap;
    keymap.add({keys("Escape"), "", "everywhere"});
    keymap.add({keys("Escape"), "list", "list"});
    keymap.add({keys("Escape"), "editor", "editor"});
    CHECK(runs(keymap, "Escape") == "everywhere");
    CHECK(runs(keymap, "Escape", {"editor"}) == "editor");
    CHECK(runs(keymap, "Escape", {"list", "editor"}) == "list"); // the nearest
    CHECK(runs(keymap, "Escape", {"terminal"}) == "everywhere");
    CHECK(runs(keymap, "Shift+Escape") == "none"); // modifiers must match exactly
    keymap.add({keys("Escape"), "list", "later"});
    CHECK(runs(keymap, "Escape", {"list"}) == "later");
    // The user's come first, even one for everywhere over a nearer built-in.
    keymap.add({keys("Escape"), "", "user", true});
    CHECK(runs(keymap, "Escape", {"list"}) == "user");
}

TEST_CASE("keys: sequences")
{
    Keymap keymap;
    keymap.add({keys("Ctrl+K Ctrl+S"), "", "sequence"});
    keymap.add({keys("Ctrl+K S"), "", "plain"});
    CHECK(runs(keymap, "Ctrl+K") == "waiting");
    CHECK(runs(keymap, "Ctrl+K Ctrl+S") == "sequence");
    CHECK(runs(keymap, "Ctrl+K S") == "plain");
    CHECK(runs(keymap, "Ctrl+K X") == "abandoned");
    CHECK(runs(keymap, "Ctrl+K X Ctrl+S") == "none"); // back to the start
    CHECK(runs(keymap, "Ctrl+S") == "none");

    // Ctrl going down again, or the first key held, doesn't break it off.
    KeySequence sequence;
    CHECK(sequence.press(press("Ctrl+K"), keymap, {}).result == KeySequence::Result::Waiting);
    CHECK(sequence.press(press("Ctrl+K", true), keymap, {}).result == KeySequence::Result::Waiting);
    CHECK(sequence.press(Event{EventType::KeyDown}, keymap, {}).result == KeySequence::Result::None);
    CHECK(sequence.waiting());
    CHECK(sequence.press(press("Ctrl+S"), keymap, {}).command == "sequence");
    CHECK(!sequence.waiting());

    // The user taking the first key for itself ends the sequences.
    keymap.add({keys("Ctrl+K"), "", "single", true});
    CHECK(runs(keymap, "Ctrl+K") == "single");
}

TEST_CASE("keys: the shortcut shown for a command")
{
    Keymap keymap;
    Contexts editor = {"editor"};
    auto shown = [&](std::string_view command, const Contexts& contexts) {
        return keysText(keymap.keysFor(command, contexts));
    };
    keymap.add({keys("Ctrl+Shift+Z"), "editor", "redo"});
    keymap.add({keys("Ctrl+Y"), "editor", "redo"});
    CHECK(shown("redo", editor) == "Ctrl+Shift+Z"); // the first
    CHECK(shown("redo", {}) == "");                 // not here
    CHECK(shown("other", editor) == "");
    keymap.add({keys("Ctrl+Shift+Z"), "editor", "other"}); // takes it over
    CHECK(shown("redo", editor) == "Ctrl+Y");
    keymap.add({keys("Ctrl+K Ctrl+R"), "", "redo", true});
    CHECK(shown("redo", editor) == "Ctrl+K Ctrl+R"); // the user's
    keymap.add({keys("Ctrl+K"), "", "other", true}); // now the sequence can't be reached
    CHECK(shown("redo", editor) == "Ctrl+Y");
}

TEST_CASE("keys: the user's file")
{
    Keymap keymap;
    keymap.add({keys("Ctrl+Y"), "editor", "do.redo"});
    keymap.add({keys("Ctrl+Z"), "editor", "do.undo"});
    keymap.add({keys("Ctrl+Z"), "", "do.other"});
    CHECK(read(R"([ // mine
        { "keys": "Ctrl+Y", "command": null },
        { "keys": "Ctrl+Z", "command": null, "context": "editor" },
        { "keys": "Ctrl+K Ctrl+C", "command": "do.copy", "context": "editor" },
    ])", keymap).empty());
    CHECK(runs(keymap, "Ctrl+Y", {"editor"}) == "none");
    CHECK(runs(keymap, "Ctrl+Z", {"editor"}) == "do.other"); // only the editor's went
    CHECK(runs(keymap, "Ctrl+K Ctrl+C", {"editor"}) == "do.copy");
    CHECK(runs(keymap, "Ctrl+K Ctrl+C") == "none");
}

TEST_CASE("keys: mistakes in the file are reported, and the rest still counts")
{
    Keymap keymap;
    std::vector<std::string> problems = read(R"([
        { "keys": "Ctrl+Foo", "command": "do.a" },
        { "keys": "Ctrl+A", "command": "typo" },
        { "keys": "Ctrl+A", "command": "do.a", "context": "typo" },
        { "keys": "Ctrl+A", "comand": "do.a" },
        { "keys": "Ctrl+A" },
        { "command": "do.a" },
        "Ctrl+A",
        { "keys": "Ctrl+B", "command": "do.b" }
    ])", keymap);
    std::vector<std::string> expected = {
        "line 2: \"Ctrl+Foo\" isn't a shortcut",
        "line 3: unknown command \"typo\"",
        "line 4: unknown context \"typo\"",
        "line 5: unknown setting \"comand\"",
        "line 6: \"command\" is missing, or isn't text",
        "line 7: \"keys\" is missing, or isn't text",
        "line 8: expected a binding, in { }",
    };
    CHECK(problems == expected);
    CHECK(keymap.bindings().size() == 1);
    CHECK(read("{}", keymap) == std::vector<std::string>{"line 1: expected a list, in [ ]"});
    CHECK(keymap.bindings().size() == 1);
}

TEST_CASE("keys: the built-in shortcuts")
{
    using namespace osmium::editor;
    Keymap keymap = defaultKeymap();
    std::set<std::string> seen;
    std::set<std::string> bound;
    for (const KeyBinding& binding : keymap.bindings())
    {
        std::string text = keysText(binding.keys);
        INFO(text);
        CHECK(findCommand(binding.command) != nullptr);
        CHECK((binding.context.empty() || isKeyContext(binding.context)));
        CHECK(seen.insert(binding.context + " " + text).second); // none twice
        bound.insert(binding.command);
    }
    CHECK(bound.size() == commands().size()); // every command has one
    CHECK(runs(keymap, "Ctrl+K Ctrl+S", {"editor"}) == "keys.edit");

    // A new key file is valid, and changes nothing.
    size_t before = keymap.bindings().size();
    auto json = osmium::Json::parse(newKeyFile());
    REQUIRE(json.has_value());
    CHECK(readKeyFile(
              *json, keymap, [](std::string_view n) { return findCommand(n) != nullptr; }, isKeyContext)
              .empty());
    CHECK(keymap.bindings().size() == before);
}

TEST_CASE("keymap: keys that are in each other's way")
{
    Keymap keymap;
    keymap.add({*parseKeys("Ctrl+S"), "", "save"});
    keymap.add({*parseKeys("Ctrl+K Ctrl+C"), "editor", "copy"});
    keymap.add({*parseKeys("Enter"), "tree", "open"});
    auto taken = [&](const char* keys, const char* context) {
        const KeyBinding* found = keymap.conflict(*parseKeys(keys), context);
        return found ? found->command : "";
    };
    CHECK(taken("Ctrl+S", "editor") == "save");
    CHECK(taken("Ctrl+S Ctrl+S", "editor") == "save"); // would never get there
    CHECK(taken("Ctrl+K", "") == "copy");              // or the other wouldn't
    CHECK(taken("Ctrl+K Ctrl+D", "") == "");
    CHECK(taken("Ctrl+K Ctrl+C", "tree") == "");
    CHECK(taken("Enter", "editor") == "");
    CHECK(taken("Enter", "field") == "open"); // a field may be in it
}
