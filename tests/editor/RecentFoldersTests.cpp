#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "editor/RecentFolders.h"

#include <string>

using namespace osmium::editor;

TEST_CASE("recent folders: the latest first, and names before paths")
{
    RecentFoldersList list({"/work/slag", "/home/osmium/notes", "/old/osmium"});
    auto shown = [&](std::string_view query) {
        list.setQuery(query);
        std::string titles;
        for (const PickerRow& row : list.rows())
        {
            titles += row.title + " ";
        }
        return titles;
    };
    CHECK(shown("") == "slag notes osmium ");
    CHECK(list.rows()[0].choice == "/work/slag");
    CHECK(shown("osm") == "osmium notes ");
    CHECK(list.rows()[0].titleMatches.size() == 3);
    CHECK(list.rows()[1].detailMatches.size() == 3);
    CHECK(shown("work") == "slag ");
    CHECK(shown("zzz").empty());
}
