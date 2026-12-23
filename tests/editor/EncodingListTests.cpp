#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "editor/EncodingList.h"

using namespace osmium::editor;
using osmium::buffer::Encoding;

TEST_CASE("encoding list: starts at the file's own, and filters")
{
    EncodingList list(Encoding::Utf16Le);
    REQUIRE(list.rows().size() == 4);
    CHECK(list.rows()[list.selected()].choice == "UTF-16 LE");
    CHECK(list.rows()[list.selected()].detail == "current");
    list.setQuery("8");
    CHECK(list.rows().size() == 2);
    CHECK(list.rows()[0].title == "UTF-8");
}
