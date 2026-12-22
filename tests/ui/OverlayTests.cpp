#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "render/Quad.h"
#include "ui/Tree.h"

#include <functional>
#include <memory>
#include <string>

using namespace osmium::ui;
using osmium::platform::Event;
using osmium::platform::EventType;
using osmium::platform::MouseButton;

namespace {

struct Popup : Widget
{
    Rect where{50, 20, 100, 40};
    bool keepsPress = true;
    int events = 0;
    int outside = 0;
    int* destroyed = nullptr;
    std::function<void()> onEvent;
    std::function<void()> onOutside;

    ~Popup() override
    {
        if (destroyed)
        {
            ++*destroyed;
        }
    }
    Rect overlayRect(const Rect&) const override
    {
        return where;
    }
    bool takesFocus() const override
    {
        return true;
    }
    bool handleEvent(const Event&) override
    {
        ++events;
        if (onEvent)
        {
            onEvent();
        }
        return true;
    }
    bool runCommand(std::string_view name) override
    {
        return name == "popup" && handleEvent({});
    }
    std::string_view keyContext() const override
    {
        return "popup";
    }
    bool pressedOutside() override
    {
        ++outside;
        if (onOutside)
        {
            onOutside();
        }
        return keepsPress;
    }
};

struct Fixture
{
    Popup* below; // fills the window
    std::unique_ptr<Tree> tree;
    osmium::render::DrawList list;

    Fixture()
    {
        auto root = std::make_unique<Popup>();
        below = root.get();
        tree = std::make_unique<Tree>(std::move(root));
        tree->setSize(200, 100);
        tree->setFocus(below);
    }
    Popup& show(int* destroyed = nullptr)
    {
        auto popup = std::make_unique<Popup>();
        popup->destroyed = destroyed;
        Popup& shown = tree->showOverlay(std::move(popup));
        tree->setFocus(&shown);
        return shown;
    }
    void press(float x, float y)
    {
        for (EventType type : {EventType::MouseDown, EventType::MouseUp})
        {
            Event event{type};
            event.x = x;
            event.y = y;
            event.button = MouseButton::Left;
            tree->dispatch(event);
        }
    }
};

} // namespace

TEST_CASE("overlay: placed where it says, and gets the mouse over it and the keys")
{
    Fixture f;
    Popup& popup = f.show();
    f.tree->updateLayout();
    CHECK(popup.bounds() == Rect{50, 20, 100, 40});
    f.press(60, 30);
    CHECK(popup.events == 2);
    CHECK(f.below->events == 0);
    f.tree->dispatch(Event{EventType::KeyDown});
    CHECK(popup.events == 3);
    CHECK(f.below->events == 0);
    CHECK(f.tree->keyContexts() == std::vector<std::string_view>{"popup"}); // not what's below
    CHECK(f.tree->runCommand("popup"));
    CHECK(popup.events == 4);
}

TEST_CASE("overlay: a press outside it")
{
    Fixture f;
    Popup& popup = f.show();
    f.press(5, 5);
    CHECK(popup.outside == 1);
    CHECK(f.below->events == 1); // only the release
    popup.keepsPress = false;
    f.press(5, 5);
    CHECK(popup.outside == 2);
    CHECK(f.below->events == 3);
    // One that closes itself and lets the press through.
    popup.onOutside = [&] { f.tree->closeOverlay(popup); };
    f.press(5, 5);
    CHECK(f.below->events == 5);
    CHECK(f.tree->focus() == f.below);
    f.press(5, 5);
    CHECK(popup.outside == 3); // it's closed, though not yet destroyed
}

TEST_CASE("overlay: closing gives the focus back, and it's destroyed later")
{
    Fixture f;
    int destroyed = 0;
    Popup& popup = f.show(&destroyed);
    popup.onEvent = [&] {
        f.tree->closeOverlay(popup);
        CHECK(destroyed == 0); // it's still running
    };
    CHECK(f.tree->dispatch(Event{EventType::KeyDown}));
    CHECK(f.tree->focus() == f.below);
    CHECK(f.tree->needsRedraw());
    f.tree->closeOverlay(popup); // again: nothing
    CHECK(f.tree->draw(f.list).has_value());
    CHECK(destroyed == 1);

    // The same when it's a mouse press that closes it.
    Popup& second = f.show(&destroyed);
    second.onEvent = [&] { f.tree->closeOverlay(second); };
    f.press(60, 30);
    CHECK(f.tree->focus() == f.below);
    CHECK(f.tree->draw(f.list).has_value());
    CHECK(destroyed == 2);
}

TEST_CASE("overlay: one on top of another")
{
    Fixture f;
    Popup& first = f.show();
    Popup& second = f.show();
    f.press(60, 30);
    CHECK(second.events == 2); // the later one is on top
    CHECK(first.events == 0);
    // The lower one goes first: the focus still ends up where it began.
    f.tree->closeOverlay(first);
    CHECK(f.tree->focus() == &second);
    f.tree->closeOverlay(second);
    CHECK(f.tree->focus() == f.below);
}

TEST_CASE("overlay: the focus isn't taken back if it has moved on, nor given to a widget that's gone")
{
    Fixture f;
    Popup& child = f.below->add(std::make_unique<Popup>());
    f.tree->setFocus(&child);
    Popup& popup = f.show();
    f.tree->setFocus(f.below);
    f.tree->closeOverlay(popup);
    CHECK(f.tree->focus() == f.below);

    f.tree->setFocus(&child);
    Popup& second = f.show();
    f.below->remove(child);
    f.tree->closeOverlay(second);
    CHECK(f.tree->focus() == nullptr);
}

TEST_CASE("overlay: the focus below can change while it's shown")
{
    Fixture f;
    Popup& child = f.below->add(std::make_unique<Popup>());
    Popup& popup = f.show();
    f.tree->setFocus(&popup);
    f.tree->setFocusBelowOverlays(&child);
    CHECK(f.tree->focus() == &popup);
    f.tree->closeOverlay(popup);
    CHECK(f.tree->focus() == &child);
    f.tree->setFocusBelowOverlays(f.below); // nothing in the way
    CHECK(f.tree->focus() == f.below);
}
