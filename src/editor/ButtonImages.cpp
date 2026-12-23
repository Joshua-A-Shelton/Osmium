#include "editor/ButtonImages.h"

#include "core/File.h"
#include "core/Log.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <string_view>
#include <utility>

namespace osmium::editor {

namespace {

constexpr std::array<std::string_view, 4> kindNames = {"close", "minimize", "maximize", "maximized"};
constexpr std::array<std::string_view, 6> stateNames = {"normal",          "hover",          "active",
                                                        "backdrop-normal", "backdrop-hover", "backdrop-active"};
// For themes that don't tell their buttons' size, such as Breeze.
constexpr float usualSize = 18.0f;
constexpr float largestSize = 128.0f;

} // namespace

ButtonImages::ButtonImages(render::Renderer& targetRenderer) : renderer(targetRenderer)
{
}

bool ButtonImages::load(const std::filesystem::path& folder)
{
    std::vector<std::string> found;
    for (size_t i = 0; !folder.empty() && i < pictureCount; ++i)
    {
        std::string name = std::format("{}-{}.svg", kindNames[i / stateCount], stateNames[i % stateCount]);
        Result<std::vector<std::byte>> bytes = readFile(folder / name);
        if (!bytes)
        {
            found.clear(); // not exported, or just being written
            break;
        }
        found.emplace_back(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    }
    if (found == files)
    {
        return false;
    }
    files = std::move(found);
    pictures.clear();
    for (Sheet& sheet : sheets)
    {
        sheet.drawn.reset();
    }
    for (const std::string& file : files)
    {
        Result<Svg> picture = Svg::read(file);
        if (!picture)
        {
            logWarning("not using the desktop's title bar buttons: {}", picture.error().message);
            pictures.clear();
            return true;
        }
        pictures.push_back(std::move(*picture));
    }
    return true;
}

ui::Size ButtonImages::size(WindowButton button) const
{
    size_t kind = button == WindowButton::Close ? 0 : button == WindowButton::Minimize ? 1 : 2;
    const Svg& picture = pictures[kind * stateCount];
    float width = picture.naturalWidth();
    float height = picture.naturalHeight();
    bool known = width >= 4 && height >= 4 && width <= largestSize && height <= largestSize;
    return known ? ui::Size{width, height} : ui::Size{usualSize, usualSize};
}

Result<ButtonImages::Sheet*> ButtonImages::sheetFor(uint32_t width, uint32_t height)
{
    for (Sheet& sheet : sheets)
    {
        if (sheet.width == width && sheet.height == height)
        {
            return &sheet;
        }
    }
    Result<render::TextureSlot> texture =
        renderer.createTexture(render::TextureFormat::Rgba8, width * stateCount, height * kindCount);
    if (!texture)
    {
        return std::unexpected(texture.error());
    }
    sheets.push_back({width, height, *texture, {}});
    return &sheets.back();
}

Result<void> ButtonImages::draw(render::DrawList& list, WindowButton button, Look look, const ui::Rect& area)
{
    auto width = static_cast<uint32_t>(std::max(0.0f, area.width));
    auto height = static_cast<uint32_t>(std::max(0.0f, area.height));
    if (width == 0 || height == 0)
    {
        return {};
    }
    Result<Sheet*> sheet = sheetFor(width, height);
    if (!sheet)
    {
        return std::unexpected(sheet.error());
    }
    size_t row = button == WindowButton::Close      ? 0
                 : button == WindowButton::Minimize ? 1
                 : look.maximized                   ? 3
                                                    : 2;
    size_t column = (look.pressed ? 2 : look.hovered ? 1 : 0) + (look.inactive ? 3 : 0);
    size_t index = row * stateCount + column;
    if (!(*sheet)->drawn[index])
    {
        std::vector<uint8_t> pixels = pictures[index].draw(width, height);
        Result<void> updated =
            renderer.updateTexture((*sheet)->texture, static_cast<uint32_t>(column) * width,
                                   static_cast<uint32_t>(row) * height, width, height, pixels, size_t{width} * 4);
        if (!updated)
        {
            return updated;
        }
        (*sheet)->drawn.set(index);
    }
    float u = 1.0f / static_cast<float>(stateCount);
    float v = 1.0f / static_cast<float>(kindCount);
    auto x = static_cast<float>(column);
    auto y = static_cast<float>(row);
    list.addTextured(area.x, area.y, area.width, area.height, (*sheet)->texture, x * u, y * v, (x + 1) * u,
                     (y + 1) * v, render::QuadKind::Picture, {1, 1, 1, 1});
    return {};
}

} // namespace osmium::editor
