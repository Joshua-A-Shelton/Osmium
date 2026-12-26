#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "editor/DefinitionList.h"

using namespace osmium::editor;

TEST_CASE("definitions: found by file and by line")
{
    DefinitionList list({{"/x/Tree.cpp", 9, "    void grow()"}, {"/x/Box.cpp", 0, "void shrink()"}});
    REQUIRE(list.rows().size() == 2);
    CHECK(list.rows()[0].title == "Tree.cpp");
    CHECK(list.rows()[0].detail == "10   void grow()");
    CHECK(list.rows()[1].choice == "1");
    list.setQuery("box");
    REQUIRE(list.rows().size() == 1);
    CHECK(list.rows()[0].choice == "1");
    CHECK(list.rows()[0].titleMatches.size() == 3);
    list.setQuery("grow");
    REQUIRE(list.rows().size() == 1);
    CHECK(list.rows()[0].choice == "0");
    CHECK(list.rows()[0].detailMatches.size() == 4);
    list.setQuery("nothing");
    CHECK(list.rows().empty());
}
