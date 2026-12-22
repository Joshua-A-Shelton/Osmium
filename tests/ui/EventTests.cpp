#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "ui/Box.h"
#include "ui/Tree.h"

#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <vector>

using namespace osmium::ui;
using osmium::platform::Event;
using osmium::platform::EventType;
using osmium::platform::MouseButton;

namespace {

// Notes every event it gets in a shared log, and handles those the test
// tells it to.
struct Probe : Widget
{
    std::string name;
    std::vector<std::string>& log;
    std::function<bool(const Event&)> onEvent = [](const Event&) { return false; };
    bool focusable = false;

    Probe(std::string probeName, std::vector<std::string>& sharedLog) : name(std::move(probeName)), log(sharedLog)
    {
    }
    bool handleEvent(const Event& event) override
    {
        log.push_back(name);
        return onEvent(event);
    }
    bool takesFocus() const override
    {
        return focusable;
    }
    void pointerLeft() override
    {
        log.push_back(name + " left");
    }
};

Event mouse(EventType type, float x, float y, MouseButton button = MouseButton::Left)
{
    Event event{type};
    event.x = x;
    event.y = y;
    event.button = button;
    return event;
}

// A parent filling 200x100, with `left` and `right` halves.
struct Fixture
{
    std::vector<std::string> log;
    Probe* parent;
    Box* row;
    Probe* left;
    Probe* right;
    std::unique_ptr<Tree> tree;

    Fixture()
    {
        auto top = std::make_unique<Probe>("parent", log);
        parent = top.get();
        row = &top->add(std::make_unique<Box>(Direction::Row));
        left = &row->add(std::make_unique<Probe>("left", log));
        right = &row->add(std::make_unique<Probe>("right", log));
        tree = std::make_unique<Tree>(std::move(top));
        tree->setSize(200, 100);
    }
    std::vector<std::string> take()
    {
        return std::exchange(log, {});
    }
};

using Names = std::vector<std::string>;
const auto handles = [](const Event&) { return true; };

} // namespace

TEST_CASE("events: the widget under the mouse first, then its parents")
{
    Fixture f;
    CHECK(!f.tree->dispatch(mouse(EventType::MouseMoved, 150, 50)));
    CHECK(f.take() == Names{"right", "parent"});
    f.right->onEvent = handles;
    CHECK(f.tree->dispatch(mouse(EventType::MouseMoved, 150, 50)));
    CHECK(f.take() == Names{"right"});
    // The wheel goes to where the pointer was last seen.
    CHECK(f.tree->dispatch(Event{EventType::Wheel}));
    CHECK(f.take() == Names{"right"});
    CHECK(!f.tree->dispatch(mouse(EventType::MouseMoved, 500, 50))); // outside the window
    CHECK(f.take() == Names{"right left"});
}

TEST_CASE("events: a widget is told when the pointer leaves it")
{
    Fixture f;
    f.left->onEvent = handles;
    f.right->onEvent = handles;
    f.tree->dispatch(mouse(EventType::MouseMoved, 10, 10));
    f.tree->dispatch(mouse(EventType::MouseMoved, 20, 10));
    f.tree->dispatch(mouse(EventType::MouseMoved, 150, 10));
    CHECK(f.take() == Names{"left", "left", "left left", "right"});
    f.tree->dispatch(Event{EventType::MouseLeft}); // the window
    CHECK(f.take() == Names{"right left"});
    // One that's gone isn't told.
    f.tree->dispatch(mouse(EventType::MouseMoved, 10, 10));
    f.row->remove(*f.left);
    f.take();
    f.tree->dispatch(mouse(EventType::MouseMoved, 150, 10));
    CHECK(f.take() == Names{"right"});
}

TEST_CASE("events: a drag stays with the widget it started in")
{
    Fixture f;
    f.left->onEvent = handles;
    f.tree->dispatch(mouse(EventType::MouseDown, 10, 10));
    f.tree->dispatch(mouse(EventType::MouseMoved, 150, 10));
    f.tree->dispatch(mouse(EventType::MouseMoved, 900, -50)); // even outside the window
    f.tree->dispatch(mouse(EventType::MouseUp, 150, 10, MouseButton::Right)); // not the button held
    f.tree->dispatch(mouse(EventType::MouseMoved, 150, 10));
    f.tree->dispatch(mouse(EventType::MouseUp, 150, 10));
    std::vector<std::string> log = f.take();
    CHECK(std::count(log.begin(), log.end(), "left") == 6);
    CHECK(std::count(log.begin(), log.end(), "right") == 0);
    f.tree->dispatch(mouse(EventType::MouseMoved, 150, 10));
    CHECK(f.take() == Names{"right", "parent"});
}

TEST_CASE("events: keys go to the focus, which clicks move")
{
    Fixture f;
    f.left->focusable = true;
    f.right->focusable = true;
    Event key{EventType::KeyDown};
    f.tree->dispatch(key);
    CHECK(f.take() == Names{"parent"}); // no focus: the root
    f.tree->setFocus(f.left);
    f.tree->dispatch(key);
    CHECK(f.take() == Names{"left", "parent"});
    f.tree->dispatch(mouse(EventType::MouseDown, 150, 50));
    CHECK(f.tree->focus() == f.right);
    f.take();
    f.tree->dispatch(key);
    CHECK(f.take() == Names{"right", "parent"});
    // Clicking something that doesn't take the focus leaves it where it is.
    f.left->focusable = false;
    f.tree->dispatch(mouse(EventType::MouseDown, 10, 50));
    CHECK(f.tree->focus() == f.right);
}

TEST_CASE("events: a widget removed while handling one")
{
    Fixture f;
    f.left->focusable = true;
    f.left->onEvent = [&](const Event&) {
        f.row->remove(*f.left); // destroys it: closing a tab from its own button
        return true;
    };
    SUBCASE("by a click")
    {
        CHECK(f.tree->dispatch(mouse(EventType::MouseDown, 10, 10)));
        // Not captured, so the next events go to what's there now.
        f.take();
        f.tree->dispatch(mouse(EventType::MouseUp, 10, 10));
        CHECK(f.take() == Names{"right", "parent"});
    }
    SUBCASE("by a key")
    {
        f.tree->setFocus(f.left);
        CHECK(f.tree->dispatch(Event{EventType::KeyDown}));
        CHECK(f.take() == Names{"left"});
    }
    CHECK(f.tree->focus() == nullptr);
    f.tree->updateLayout();
    CHECK(f.right->bounds() == Rect{0, 0, 200, 100}); // laid out again, over the gap
}

TEST_CASE("events: removing a parent forgets the focus and drag below it")
{
    Fixture f;
    f.left->focusable = true;
    f.left->onEvent = handles;
    f.tree->dispatch(mouse(EventType::MouseDown, 10, 10));
    REQUIRE(f.tree->focus() == f.left);
    f.parent->remove(*f.row);
    CHECK(f.tree->focus() == nullptr);
    f.take();
    f.tree->dispatch(mouse(EventType::MouseMoved, 10, 10));
    CHECK(f.take() == Names{"parent"});
}
