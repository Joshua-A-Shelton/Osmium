#include "text/FontFinder.h"

#include "core/File.h"
#include "core/Utf8.h"
#include "text/BigEndianReader.h"

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <fstream>
#include <system_error>

namespace osmium::text {

namespace {

constexpr uint32_t tagOf(const char (&name)[5])
{
    return static_cast<uint32_t>(static_cast<uint8_t>(name[0])) << 24 |
           static_cast<uint32_t>(static_cast<uint8_t>(name[1])) << 16 |
           static_cast<uint32_t>(static_cast<uint8_t>(name[2])) << 8 | static_cast<uint8_t>(name[3]);
}

constexpr uint32_t mostTables = 200;
constexpr uint32_t mostNameBytes = 1024 * 1024;

std::vector<std::byte> readPart(std::ifstream& file, uint64_t offset, size_t length)
{
    std::vector<std::byte> bytes(length);
    file.clear();
    file.seekg(static_cast<std::streamoff>(offset));
    file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(length));
    bytes.resize(static_cast<size_t>(std::max<std::streamsize>(file.gcount(), 0)));
    return bytes;
}

std::string fromUtf16(std::span<const std::byte> bytes)
{
    BigEndianReader reader(bytes);
    std::string text;
    for (size_t left = bytes.size() / 2; left > 0; --left)
    {
        char32_t unit = reader.u16();
        // No family's name needs the characters beyond.
        appendUtf8(text, unit >= 0xD800 && unit < 0xE000 ? replacementCharacter : unit);
    }
    return text;
}

char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool isSame(std::string_view a, std::string_view b)
{
    return std::ranges::equal(a, b, {}, lower, lower);
}

// Without spaces, dashes and case: "Noto Sans" is in NotoSans-Regular.ttf.
std::string lettersOf(std::string_view name)
{
    std::string letters;
    for (char c : name)
    {
        if (c != ' ' && c != '-' && c != '_')
        {
            letters += lower(c);
        }
    }
    return letters;
}

// How far it is from what's wanted; nothing if it's another font.
std::optional<int> distanceFrom(const FontNames& names, std::string_view name)
{
    bool isFamily = std::ranges::any_of(names.families, [&](const std::string& family) { return isSame(family, name); });
    if (!isFamily && !isSame(names.fullName, name))
    {
        return std::nullopt;
    }
    int distance = isFamily ? std::abs(int{names.weight} - 400) + (names.isItalic ? 1000 : 0) : 0;
    return distance + (names.hasOutlines ? 0 : 10000);
}

} // namespace

Result<FontNames> readFontNames(const std::filesystem::path& path)
{
    auto bad = [](const char* why) { return fail(ErrorCode::InvalidData, why); };
    std::ifstream file(path, std::ios::binary);
    std::vector<std::byte> start = readPart(file, 0, 12);
    BigEndianReader header(start);
    uint32_t version = header.u32();
    uint32_t tableCount = header.u16();
    if (!header.ok() || tableCount > mostTables ||
        (version != 0x00010000 && version != tagOf("true") && version != tagOf("OTTO")))
    {
        return bad("not a font that can be read");
    }
    FontNames names;
    std::vector<std::byte> directory = readPart(file, 12, size_t{tableCount} * 16);
    BigEndianReader tables(directory);
    std::vector<std::byte> nameTable;
    std::vector<std::byte> os2Table;
    for (uint32_t i = 0; i < tableCount; ++i)
    {
        uint32_t tag = tables.u32();
        tables.skip(4);
        uint32_t offset = tables.u32();
        uint32_t length = tables.u32();
        if (!tables.ok())
        {
            return bad("the font's table directory is cut off");
        }
        if (tag == tagOf("name"))
        {
            nameTable = readPart(file, offset, std::min(length, mostNameBytes));
        }
        else if (tag == tagOf("OS/2"))
        {
            os2Table = readPart(file, offset, std::min<uint32_t>(length, 64));
        }
        names.hasOutlines = names.hasOutlines || tag == tagOf("glyf");
    }

    BigEndianReader os2(os2Table);
    os2.seek(4);
    uint16_t weight = os2.u16();
    os2.seek(62);
    uint16_t selection = os2.u16();
    if (os2.ok())
    {
        names.weight = weight;
        names.isItalic = (selection & 1) != 0;
    }

    BigEndianReader reader(nameTable);
    reader.skip(2);
    uint32_t count = reader.u16();
    uint32_t strings = reader.u16();
    for (uint32_t i = 0; i < count; ++i)
    {
        uint16_t platform = reader.u16();
        reader.skip(2); // encoding: Windows' are all UTF-16 for what's wanted here
        uint16_t language = reader.u16();
        uint16_t kind = reader.u16();
        size_t length = reader.u16();
        size_t offset = size_t{strings} + reader.u16();
        if (!reader.ok())
        {
            break;
        }
        bool isEnglish = platform == 0 || (platform == 3 && language == 0x0409);
        if (!isEnglish || offset > nameTable.size() || length > nameTable.size() - offset)
        {
            continue;
        }
        std::string text = fromUtf16(std::span<const std::byte>(nameTable).subspan(offset, length));
        if (kind == 1 || kind == 16) // the family of four styles, and of all
        {
            names.families.push_back(std::move(text));
        }
        else if (kind == 4)
        {
            names.fullName = std::move(text);
        }
    }
    if (names.families.empty())
    {
        return bad("the font has no name");
    }
    return names;
}

std::optional<std::filesystem::path> findFont(std::span<const std::filesystem::path> folders, std::string_view name)
{
    std::string letters = lettersOf(name);
    if (letters.empty())
    {
        return std::nullopt;
    }
    std::vector<std::filesystem::path> likely;
    std::vector<std::filesystem::path> others;
    for (const std::filesystem::path& folder : folders)
    {
        std::error_code error;
        std::filesystem::recursive_directory_iterator entry(
            folder, std::filesystem::directory_options::skip_permission_denied, error);
        for (; !error && entry != std::filesystem::recursive_directory_iterator(); entry.increment(error))
        {
            std::string extension = lettersOf(pathText(entry->path().extension()));
            if (extension == ".ttf" || extension == ".otf")
            {
                bool fits = lettersOf(pathText(entry->path().stem())).starts_with(letters);
                (fits ? likely : others).push_back(entry->path());
            }
        }
    }
    std::optional<std::filesystem::path> best;
    int least = 0;
    for (std::vector<std::filesystem::path>* files : {&likely, &others})
    {
        std::ranges::sort(*files); // always the same one, if there are several
        for (const std::filesystem::path& file : *files)
        {
            Result<FontNames> names = readFontNames(file);
            std::optional<int> distance = names ? distanceFrom(*names, name) : std::nullopt;
            if (distance && (!best || *distance < least))
            {
                best = file;
                least = *distance;
            }
            if (best && least == 0)
            {
                return best;
            }
        }
        if (best && least < 10000)
        {
            return best; // its family is among the likely ones, so all of it is
        }
    }
    return best;
}

} // namespace osmium::text
