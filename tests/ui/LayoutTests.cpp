#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "render/Quad.h"
#include "ui/Box.h"
#include "ui/Tree.h"

#include <memory>

using namespace osmium::ui;

namespace {

// A widget with a natural size chosen by the test.
struct Block : Widget
{
    Size natural;
    explicit Block(Size size = {}) : natural(size)
    {
    }
    Size naturalSize() const override
    {
        return natural;
    }
};

Widget& addBlock(Widget& parent, Length length, Size natural = {})
{
    Widget& block = parent.add(std::make_unique<Block>(natural));
    block.setLength(length);
    return block;
}

} // namespace

TEST_CASE("layout: a column gives natural heights first and the rest to shares")
{
    auto column = std::make_unique<Box>(Direction::Column);
    Widget& view = addBlock(*column, Length::share());
    Widget& status = addBlock(*column, Length::natural(), {0, 22});
    Tree tree(std::move(column));
    tree.setSize(800, 600);
    tree.updateLayout();
    CHECK(view.bounds() == Rect{0, 0, 800, 578});
    CHECK(status.bounds() == Rect{0, 578, 800, 22});

    // Resizing lays it out again.
    tree.setSize(400, 300);
    tree.updateLayout();
    CHECK(view.bounds() == Rect{0, 0, 400, 278});

    // Too short for everything: the sized child keeps its height.
    tree.setSize(400, 30);
    tree.updateLayout();
    CHECK(view.bounds() == Rect{0, 0, 400, 8});
    CHECK(status.bounds() == Rect{0, 8, 400, 22});
    tree.setSize(400, 10);
    tree.updateLayout();
    CHECK(view.bounds() == Rect{0, 0, 400, 0});
    CHECK(status.bounds() == Rect{0, 0, 400, 10});
}

TEST_CASE("layout: shares split by weight, on whole pixels, without gaps")
{
    auto row = std::make_unique<Box>(Direction::Row);
    Box& box = *row;
    for (int i = 0; i < 3; ++i)
    {
        addBlock(box, Length::share());
    }
    Tree tree(std::move(row));
    tree.setSize(100, 50);
    tree.updateLayout();
    float edge = 0;
    for (const auto& child : box.children())
    {
        CHECK(child->bounds().x == edge);
        CHECK(child->bounds().width == doctest::Approx(33.3).epsilon(0.03));
        edge += child->bounds().width;
    }
    CHECK(edge == 100);

    box.children()[0]->setLength(Length::share(2));
    tree.updateLayout();
    CHECK(box.children()[0]->bounds().width == 50);
}

TEST_CASE("layout: fixed lengths follow the display scale")
{
    auto row = std::make_unique<Box>(Direction::Row);
    Widget& panel = addBlock(*row, Length::fixed(200));
    Widget& rest = addBlock(*row, Length::share());
    Tree tree(std::move(row));
    tree.setSize(1000, 100);
    tree.updateLayout();
    CHECK(panel.bounds() == Rect{0, 0, 200, 100});
    tree.setDisplayScale(1.5f);
    tree.updateLayout();
    CHECK(panel.bounds() == Rect{0, 0, 300, 100});
    CHECK(rest.bounds() == Rect{300, 0, 700, 100});
}

TEST_CASE("layout: nested boxes, and a box's own natural size")
{
    auto column = std::make_unique<Box>(Direction::Column);
    Box& bar = column->add(std::make_unique<Box>(Direction::Row));
    bar.setLength(Length::natural());
    addBlock(bar, Length::natural(), {30, 20});
    Widget& second = addBlock(bar, Length::natural(), {40, 25});
    Widget& body = addBlock(*column, Length::share());
    CHECK(bar.naturalSize().width == 70);
    CHECK(bar.naturalSize().height == 25);
    Tree tree(std::move(column));
    tree.setSize(200, 100);
    tree.updateLayout();
    CHECK(second.bounds() == Rect{30, 0, 40, 25});
    CHECK(body.bounds() == Rect{0, 25, 200, 75});
}

TEST_CASE("layout: only a change asks for a new frame")
{
    auto column = std::make_unique<Box>(Direction::Column);
    Box& box = *column;
    Tree tree(std::move(column));
    tree.setSize(100, 100);
    CHECK(tree.needsRedraw()); // the first frame
    auto frame = [&] {
        osmium::render::DrawList list;
        REQUIRE(tree.draw(list).has_value());
    };
    frame();
    CHECK(!tree.needsRedraw());
    tree.setSize(100, 100); // the same
    CHECK(!tree.needsRedraw());
    Widget& child = addBlock(box, Length::share());
    CHECK(tree.needsRedraw());
    frame();
    CHECK(child.bounds() == Rect{0, 0, 100, 100});
    child.requestRedraw();
    CHECK(tree.needsRedraw());
    frame();
    box.remove(child);
    CHECK(tree.needsRedraw());
}
