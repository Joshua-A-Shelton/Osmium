#include "project/Ignore.h"

#include "core/File.h"

#include <algorithm>
#include <cctype>
#include <system_error>
#include <utility>

namespace osmium::project {

namespace {

char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

char upper(char c)
{
    return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
}

// "[:digit:]" and so on; nothing for an unknown name.
std::optional<bool> isInNamedSet(std::string_view name, char c)
{
    struct Named
    {
        std::string_view name;
        int (*contains)(int);
    };
    constexpr Named sets[] = {
        {"alnum", std::isalnum}, {"alpha", std::isalpha}, {"blank", std::isblank}, {"cntrl", std::iscntrl},
        {"digit", std::isdigit}, {"graph", std::isgraph}, {"lower", std::islower}, {"print", std::isprint},
        {"punct", std::ispunct}, {"space", std::isspace}, {"upper", std::isupper}, {"xdigit", std::isxdigit},
    };
    auto found = std::ranges::find(sets, name, &Named::name);
    if (found == std::end(sets))
    {
        return std::nullopt;
    }
    unsigned char byte = static_cast<unsigned char>(c);
    return byte < 128 && found->contains(byte) != 0;
}

struct SetResult
{
    size_t end = 0; // after the "]"
    bool contains = false;
};

// A set such as "[a-z_]" or "[!0-9]", which starts at `at`. Nothing if it's
// malformed: then no name fits the pattern.
std::optional<SetResult> readSet(std::string_view pattern, size_t at, char c)
{
    size_t i = at + 1;
    bool negated = i < pattern.size() && (pattern[i] == '!' || pattern[i] == '^');
    i += negated ? 1 : 0;
    // One character, maybe after a backslash.
    auto readCharacter = [&]() -> std::optional<char> {
        i += i < pattern.size() && pattern[i] == '\\' ? 1 : 0;
        return i < pattern.size() ? std::optional(pattern[i++]) : std::nullopt;
    };
    auto byte = [](char x) { return static_cast<unsigned char>(x); };
    bool contains = false;
    std::optional<char> before; // that a range could start with
    for (bool first = true; first || i >= pattern.size() || pattern[i] != ']'; first = false) // "[]a]" has a "]"
    {
        if (i >= pattern.size())
        {
            return std::nullopt;
        }
        if (pattern[i] == '-' && before && i + 1 < pattern.size() && pattern[i + 1] != ']')
        {
            ++i;
            std::optional<char> last = readCharacter();
            if (!last)
            {
                return std::nullopt;
            }
            contains |= byte(*before) <= byte(c) && byte(c) <= byte(*last);
            before.reset();
            continue;
        }
        if (pattern.substr(i).starts_with("[:"))
        {
            size_t end = pattern.find(']', i + 2);
            if (end == std::string_view::npos)
            {
                return std::nullopt;
            }
            if (end > i + 2 && pattern[end - 1] == ':')
            {
                std::optional<bool> named = isInNamedSet(pattern.substr(i + 2, end - 1 - (i + 2)), c);
                if (!named)
                {
                    return std::nullopt;
                }
                contains |= *named;
                before.reset();
                i = end + 1;
                continue;
            }
        }
        before = readCharacter();
        if (!before)
        {
            return std::nullopt;
        }
        contains |= *before == c;
    }
    return SetResult{i + 1, contains != negated};
}

// If one character of a name fits what's at `at` in the pattern: where the
// pattern goes on.
std::optional<size_t> fitOne(std::string_view pattern, size_t at, char c, bool ignoreCase)
{
    switch (pattern[at])
    {
    case '?':
        return at + 1;
    case '[':
    {
        std::optional<SetResult> set = readSet(pattern, at, c);
        if (set && ignoreCase && !set->contains)
        {
            set = readSet(pattern, at, c == lower(c) ? upper(c) : lower(c));
        }
        return set && set->contains ? std::optional(set->end) : std::nullopt;
    }
    case '\\':
        if (++at == pattern.size())
        {
            return std::nullopt;
        }
        [[fallthrough]];
    default:
        return pattern[at] == c || (ignoreCase && lower(pattern[at]) == lower(c)) ? std::optional(at + 1)
                                                                                   : std::nullopt;
    }
}

// Whether a whole name fits a pattern without slashes.
//
// A "*" first stands for nothing. If the rest doesn't fit, it's tried again
// with one character more. Only the last "*" needs that: whatever a longer
// earlier one could reach, the last one can too. So there's no trying of all
// combinations, and the time is at most the lengths multiplied.
bool fitsName(std::string_view pattern, std::string_view name, bool ignoreCase)
{
    size_t p = 0;
    size_t n = 0;
    std::optional<size_t> afterStar;
    size_t starEnd = 0; // how far into the name the star reaches
    while (p < pattern.size() || n < name.size())
    {
        if (p < pattern.size() && pattern[p] == '*')
        {
            afterStar = ++p;
            starEnd = n;
            continue;
        }
        std::optional<size_t> next =
            p < pattern.size() && n < name.size() ? fitOne(pattern, p, name[n], ignoreCase) : std::nullopt;
        if (next)
        {
            p = *next;
            ++n;
        }
        else if (afterStar && starEnd < name.size())
        {
            p = *afterStar;
            n = ++starEnd;
        }
        else
        {
            return false;
        }
    }
    return true;
}

// "a/b*/c" as "a", "b*" and "c". A slash in a set doesn't count.
std::vector<std::string> splitPattern(std::string_view pattern)
{
    std::vector<std::string> parts(1);
    for (size_t i = 0; i < pattern.size();)
    {
        bool escaped = pattern[i] == '\\' && i + 1 < pattern.size();
        if (pattern[i + (escaped ? 1 : 0)] == '/')
        {
            parts.emplace_back();
            i += escaped ? 2 : 1;
            continue;
        }
        size_t end = i + (escaped ? 2 : 1);
        if (pattern[i] == '[')
        {
            std::optional<SetResult> set = readSet(pattern, i, 'x');
            end = set ? set->end : end;
        }
        parts.back().append(pattern.substr(i, end - i));
        i = end;
    }
    return parts;
}

// "**", for any number of folders.
bool isAnyFolders(std::string_view part)
{
    return part.size() >= 2 && part.find_first_not_of('*') == std::string_view::npos;
}

// Spaces at the end don't count, unless there's a backslash before.
std::string_view withoutSpacesAtEnd(std::string_view line)
{
    size_t end = 0;
    for (size_t i = 0; i < line.size(); ++i)
    {
        if (line[i] == '\\')
        {
            i = std::min(i + 1, line.size() - 1);
            end = i + 1;
        }
        else if (line[i] != ' ')
        {
            end = i + 1;
        }
    }
    return line.substr(0, end);
}

std::optional<std::string> readText(const std::filesystem::path& path)
{
    Result<std::vector<std::byte>> bytes = readFile(path);
    return bytes ? std::optional(std::string(reinterpret_cast<const char*>(bytes->data()), bytes->size()))
                 : std::nullopt;
}

// The repository's folder with info/exclude. That's ".git", unless it's a
// file: for submodules and further working trees, it says where to look.
std::filesystem::path gitFolder(const std::filesystem::path& top)
{
    auto pathIn = [](const std::filesystem::path& base, std::string_view text) {
        text = text.substr(0, text.find_first_of("\r\n"));
        return base / std::filesystem::path(std::u8string(text.begin(), text.end()));
    };
    std::filesystem::path git = top / ".git";
    std::error_code error;
    if (std::filesystem::is_directory(git, error))
    {
        return git;
    }
    constexpr std::string_view key = "gitdir: ";
    std::optional<std::string> pointer = readText(git);
    if (!pointer || !pointer->starts_with(key))
    {
        return {};
    }
    git = pathIn(top, std::string_view(*pointer).substr(key.size()));
    std::optional<std::string> common = readText(git / "commondir");
    return common ? pathIn(git, *common) : git;
}

} // namespace

// --- One file ---------------------------------------------------------------------

IgnoreFile::IgnoreFile(std::string_view text, bool caseDoesntMatter) : ignoreCase(caseDoesntMatter)
{
    constexpr std::string_view byteOrderMark = "\xEF\xBB\xBF";
    if (text.starts_with(byteOrderMark))
    {
        text.remove_prefix(byteOrderMark.size());
    }
    while (!text.empty())
    {
        std::string_view line = text.substr(0, text.find('\n'));
        text.remove_prefix(std::min(text.size(), line.size() + 1));
        if (line.ends_with('\r'))
        {
            line.remove_suffix(1);
        }
        if (line.starts_with('#'))
        {
            continue;
        }
        line = withoutSpacesAtEnd(line);
        Pattern pattern;
        if (line.starts_with('!'))
        {
            pattern.negated = true;
            line.remove_prefix(1);
        }
        if (line.ends_with('/'))
        {
            pattern.onlyFolders = true;
            line.remove_suffix(1);
        }
        pattern.anywhere = !line.contains('/');
        if (line.starts_with('/'))
        {
            line.remove_prefix(1);
        }
        if (!line.empty())
        {
            pattern.parts = pattern.anywhere ? std::vector{std::string(line)} : splitPattern(line);
            patterns.push_back(std::move(pattern));
        }
    }
}

// The same as in fitsName, with names for characters and "**" for "*".
bool IgnoreFile::fits(const Pattern& pattern, std::span<const std::string> path) const
{
    if (pattern.anywhere)
    {
        return fitsName(pattern.parts.front(), path.back(), ignoreCase);
    }
    const std::vector<std::string>& parts = pattern.parts;
    size_t p = 0;
    size_t n = 0;
    std::optional<size_t> afterAny;
    size_t anyEnd = 0;
    while (p < parts.size() || n < path.size())
    {
        if (p < parts.size() && isAnyFolders(parts[p]))
        {
            if (++p == parts.size())
            {
                return n < path.size(); // "a/**" is what's in a, not a itself
            }
            afterAny = p;
            anyEnd = n;
        }
        else if (p < parts.size() && n < path.size() && fitsName(parts[p], path[n], ignoreCase))
        {
            ++p;
            ++n;
        }
        else if (afterAny && anyEnd < path.size())
        {
            p = *afterAny;
            n = ++anyEnd;
        }
        else
        {
            return false;
        }
    }
    return true;
}

std::optional<bool> IgnoreFile::decide(std::span<const std::string> path, bool isFolder) const
{
    // The last pattern that fits counts.
    for (size_t i = patterns.size(); i-- > 0;)
    {
        const Pattern& pattern = patterns[i];
        if ((isFolder || !pattern.onlyFolders) && fits(pattern, path))
        {
            return !pattern.negated;
        }
    }
    return std::nullopt;
}

// --- All that applies in a folder -------------------------------------------------

void Ignores::add(const std::filesystem::path& file)
{
    if (std::optional<std::string> text = readText(file))
    {
        IgnoreFile read(*text);
        if (!read.empty())
        {
            nearest = std::make_shared<const Source>(std::move(read), folder.size(), nearest);
        }
    }
}

Ignores Ignores::ofRepository(const std::filesystem::path& top, const std::shared_ptr<const Source>& user)
{
    Ignores ignores;
    ignores.inRepository = true;
    ignores.user = user;
    ignores.nearest = user;
    if (std::filesystem::path git = gitFolder(top); !git.empty())
    {
        ignores.add(git / "info" / "exclude");
    }
    ignores.add(top / ".gitignore");
    return ignores;
}

Ignores Ignores::of(const std::filesystem::path& folder, const std::filesystem::path& userFile)
{
    Ignores ignores;
    ignores.add(userFile);
    ignores.user = std::exchange(ignores.nearest, nullptr); // it's only for repositories

    // Up to the repository's top, if it's in one.
    std::vector<std::filesystem::path> below;
    std::filesystem::path top = folder;
    std::error_code error;
    while (!std::filesystem::exists(top / ".git", error))
    {
        if (!top.has_relative_path()) // the root of the file system
        {
            return ignores;
        }
        below.push_back(top);
        top = top.parent_path();
    }
    // And down again. That the folder is ignored itself doesn't count: it
    // was chosen all the same.
    ignores = ofRepository(top, ignores.user);
    for (size_t i = below.size(); i-- > 0;)
    {
        ignores = ignores.inside(below[i], false);
    }
    return ignores;
}

Ignores Ignores::inside(const std::filesystem::path& subfolder, bool isIgnored) const
{
    Ignores ignores = *this;
    std::error_code error;
    if (everything || isIgnored)
    {
        // Nothing in it can be unignored, so there's nothing to read.
        ignores.everything = true;
    }
    else if (std::filesystem::exists(subfolder / ".git", error))
    {
        return ofRepository(subfolder, user);
    }
    else if (inRepository)
    {
        ignores.folder.push_back(pathText(subfolder.filename()));
        ignores.add(subfolder / ".gitignore");
    }
    return ignores;
}

bool Ignores::contains(const std::filesystem::path& name, bool isFolder) const
{
    if (everything || !nearest)
    {
        return everything;
    }
    std::vector<std::string> path = folder;
    path.push_back(pathText(name));
    for (const Source* source = nearest.get(); source; source = source->outer.get())
    {
        if (std::optional<bool> decided = source->file.decide(std::span(path).subspan(source->depth), isFolder))
        {
            return *decided;
        }
    }
    return false;
}

} // namespace osmium::project
