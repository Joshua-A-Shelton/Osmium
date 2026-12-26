#include "editor/DotNetAdvice.h"

#include "core/File.h"

#include <format>
#include <vector>

namespace osmium::editor {

namespace {

// A line such as: ID_LIKE="ubuntu debian"
std::string valueOf(std::string_view osRelease, std::string_view key)
{
    while (!osRelease.empty())
    {
        std::string_view line = osRelease.substr(0, osRelease.find('\n'));
        osRelease.remove_prefix(std::min(osRelease.size(), line.size() + 1));
        if (line.starts_with(key) && line.substr(key.size()).starts_with('='))
        {
            line.remove_prefix(key.size() + 1);
            while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
            {
                line.remove_suffix(1);
            }
            bool isQuoted =
                line.size() >= 2 && (line.front() == '"' || line.front() == '\'') && line.back() == line.front();
            return std::string(isQuoted ? line.substr(1, line.size() - 2) : line);
        }
    }
    return "";
}

} // namespace

DotNetAdvice adviceForLinux(std::string_view osRelease)
{
    // Its own name first, then what it's made from, the closest first.
    std::string names = valueOf(osRelease, "ID") + " " + valueOf(osRelease, "ID_LIKE");
    for (std::string_view rest = names; !rest.empty();)
    {
        std::string_view name = rest.substr(0, rest.find(' '));
        rest.remove_prefix(std::min(rest.size(), name.size() + 1));
        if (name == "arch")
        {
            return {.command = "sudo pacman -S dotnet-runtime", .page = {}, .pageLabel = {}};
        }
        if (name == "ubuntu")
        {
            return {.command = "sudo apt install dotnet-runtime-10.0", .page = {}, .pageLabel = {}};
        }
        if (name == "fedora" || name == "rhel" || name == "centos")
        {
            return {.command = "sudo dnf install dotnet-runtime-10.0", .page = {}, .pageLabel = {}};
        }
        if (name == "debian") // its own packages don't have it
        {
            return {.command = {},
                    .page = "https://learn.microsoft.com/dotnet/core/install/linux-debian",
                    .pageLabel = "Installation Guide"};
        }
    }
    return {};
}

DotNetAdvice adviceForWindows()
{
    return {.command = {}, .page = "https://dotnet.microsoft.com/download/dotnet/10.0", .pageLabel = "Download Page"};
}

DotNetAdvice dotNetAdvice()
{
#if defined(_WIN32)
    return adviceForWindows();
#else
    Result<std::vector<std::byte>> file = readFile("/etc/os-release");
    return file ? adviceForLinux({reinterpret_cast<const char*>(file->data()), file->size()}) : DotNetAdvice();
#endif
}

std::string noDotNetText(std::string_view plugin, const DotNetAdvice& advice)
{
    std::string start = std::format("The plugin \"{}\" needs .NET 10 or newer, which wasn't found. ", plugin);
    return !advice.command.empty() ? start + "Install it with:\n" + advice.command + "\nthen choose Restart."
           : !advice.page.empty()  ? start + "Install it, then choose Restart."
                                   : start + "Install it with your package manager, then choose Restart.";
}

} // namespace osmium::editor
