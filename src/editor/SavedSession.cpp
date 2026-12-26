#include "editor/SavedSession.h"

#include "core/File.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <utility>

namespace osmium::editor {

namespace {

constexpr std::pair<PanelKind, std::string_view> panelNames[] = {
    {PanelKind::Files, "files"},
    {PanelKind::Search, "search"},
    {PanelKind::Problems, "problems"},
    {PanelKind::References, "references"},
    {PanelKind::Plugins, "plugins"},
};

std::string_view nameOf(PanelKind panel)
{
    for (const auto& [kind, name] : panelNames)
    {
        if (kind == panel)
        {
            return name;
        }
    }
    return "";
}

std::optional<PanelKind> panelNamed(const Json* json)
{
    for (const auto& [kind, name] : panelNames)
    {
        if (json && json->string() && *json->string() == name)
        {
            return kind;
        }
    }
    return std::nullopt;
}

// --- Writing ------------------------------------------------------------------------

Json toJson(size_t number)
{
    return Json(static_cast<double>(number));
}

template <class Items, class Convert>
Json toArray(const Items& items, Convert convert)
{
    Json::Array array;
    for (const auto& item : items)
    {
        array.push_back(convert(item));
    }
    return Json(std::move(array));
}

Json toJson(const TextPlace& place)
{
    return Json(Json::Array{toJson(place.line), toJson(place.column)});
}

Json toJson(const PaneLayout::Node& node)
{
    Json::Object json = {{"share", Json(node.share)}, {"length", Json(node.length)}};
    if (node.children.empty())
    {
        json.push_back({"pane", toJson(node.number)});
        json.push_back({"fixed", Json(node.fixed)});
        json.push_back({"hidden", Json(node.hidden)});
    }
    else
    {
        json.push_back({"split", Json(node.direction == ui::Direction::Row ? "row" : "column")});
        json.push_back({"children", toArray(node.children, [](const auto& child) { return toJson(child); })});
    }
    return Json(std::move(json));
}

Json toJson(const SavedTab& tab)
{
    if (tab.panel)
    {
        return Json(Json::Object{{"panel", Json(nameOf(*tab.panel))}});
    }
    Json::Object json = {
        {"file", Json(pathText(tab.file))},
        {"caret", toJson(tab.caret)},
        {"anchor", toJson(tab.anchor)},
        {"scroll", Json(Json::Array{Json(tab.scroll.line), Json(tab.scroll.column)})},
    };
    if (tab.readOnly)
    {
        json.push_back({"readOnly", Json(true)});
    }
    return Json(std::move(json));
}

// --- Reading ------------------------------------------------------------------------

double number(const Json* json)
{
    return json && json->number() ? *json->number() : 0;
}

// A whole number from 0, as far as a double can tell them apart.
size_t count(const Json* json)
{
    double value = number(json);
    return value > 0 && value <= 9007199254740992.0 ? static_cast<size_t>(value) : 0;
}

bool flag(const Json* json)
{
    return json && json->boolean() && *json->boolean();
}

const Json::Array& array(const Json* json)
{
    static const Json::Array none;
    return json && json->array() ? *json->array() : none;
}

std::pair<const Json*, const Json*> pair(const Json* json)
{
    const Json::Array& items = array(json);
    return items.size() == 2 ? std::pair(&items[0], &items[1]) : std::pair<const Json*, const Json*>();
}

TextPlace readPlace(const Json* json)
{
    auto [line, column] = pair(json);
    return {count(line), count(column)};
}

PaneLayout::Node readLayout(const Json* json)
{
    PaneLayout::Node node;
    if (!json)
    {
        return node;
    }
    node.share = number(json->find("share"));
    node.length = number(json->find("length"));
    node.number = count(json->find("pane"));
    node.fixed = flag(json->find("fixed"));
    node.hidden = flag(json->find("hidden"));
    const Json* split = json->find("split");
    node.direction = split && split->string() && *split->string() == "column" ? ui::Direction::Column
                                                                               : ui::Direction::Row;
    for (const Json& child : array(json->find("children")))
    {
        node.children.push_back(readLayout(&child));
    }
    return node;
}

SavedTab readTab(const Json& json)
{
    SavedTab tab;
    tab.panel = panelNamed(json.find("panel"));
    if (const Json* file = json.find("file"); file && file->string())
    {
        tab.file = pathFromText(*file->string());
    }
    tab.readOnly = flag(json.find("readOnly"));
    tab.caret = readPlace(json.find("caret"));
    tab.anchor = readPlace(json.find("anchor"));
    auto [line, column] = pair(json.find("scroll"));
    tab.scroll = {std::max(0.0, number(line)), std::max(0.0, number(column))};
    return tab;
}

} // namespace

Json toJson(const SavedSession& session)
{
    auto number = [](size_t value) { return toJson(value); };
    Json::Array windows;
    for (const SavedWindow& window : session.windows)
    {
        windows.push_back(Json(Json::Object{
            {"width", Json(static_cast<double>(window.size.width))},
            {"height", Json(static_cast<double>(window.size.height))},
            {"maximized", Json(window.size.maximized)},
            {"layout", toJson(window.layout)},
        }));
    }
    Json::Array panes;
    for (const SavedPane& pane : session.panes)
    {
        panes.push_back(Json(Json::Object{
            {"pane", toJson(pane.number)},
            {"active", toJson(pane.active)},
            {"recent", toArray(pane.recent, number)},
            {"tabs", toArray(pane.tabs, [](const SavedTab& tab) { return toJson(tab); })},
        }));
    }
    Json::Array hidden;
    for (const auto& [panel, place] : session.panelPlaces)
    {
        // The index may be the largest number there is, for "last".
        size_t index = std::min<size_t>(place.index, 1000000);
        hidden.push_back(Json(Json::Object{
            {"panel", Json(nameOf(panel))}, {"pane", toJson(place.pane)}, {"index", toJson(index)}}));
    }
    return Json(Json::Object{
        {"windows", Json(std::move(windows))},
        {"panes", Json(std::move(panes))},
        {"recentPanes", toArray(session.recentPanes, number)},
        {"hiddenPanels", Json(std::move(hidden))},
        {"expandedFolders",
         toArray(session.expandedFolders, [](const std::filesystem::path& path) { return Json(pathText(path)); })},
    });
}

SavedSession readSession(const Json& json)
{
    SavedSession session;
    for (const Json& window : array(json.find("windows")))
    {
        constexpr double most = 100000;
        session.windows.push_back({
            .layout = readLayout(window.find("layout")),
            .size = {static_cast<int>(std::clamp(number(window.find("width")), 0.0, most)),
                     static_cast<int>(std::clamp(number(window.find("height")), 0.0, most)),
                     flag(window.find("maximized"))},
        });
    }
    for (const Json& pane : array(json.find("panes")))
    {
        SavedPane& saved = session.panes.emplace_back();
        saved.number = count(pane.find("pane"));
        saved.active = count(pane.find("active"));
        for (const Json& index : array(pane.find("recent")))
        {
            saved.recent.push_back(count(&index));
        }
        for (const Json& tab : array(pane.find("tabs")))
        {
            saved.tabs.push_back(readTab(tab)); // one with neither is there for the others' indexes
        }
    }
    for (const Json& pane : array(json.find("recentPanes")))
    {
        session.recentPanes.push_back(count(&pane));
    }
    for (const Json& place : array(json.find("hiddenPanels")))
    {
        if (std::optional<PanelKind> panel = panelNamed(place.find("panel")))
        {
            session.panelPlaces[*panel] = {count(place.find("pane")), count(place.find("index"))};
        }
    }
    for (const Json& folder : array(json.find("expandedFolders")))
    {
        if (folder.string())
        {
            session.expandedFolders.push_back(pathFromText(*folder.string()));
        }
    }
    return session;
}

} // namespace osmium::editor
