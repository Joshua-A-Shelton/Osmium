#pragma once

// What to do when .NET is missing, which plugins need (spec §9.3). On Linux it
// comes from the distribution's packages, on Windows from Microsoft.

#include <string>
#include <string_view>

namespace osmium::editor {

struct DotNetAdvice
{
    std::string command;   // that installs it; or
    std::string page;      // one about how to; or neither
    std::string pageLabel; // for a button that opens it
};

// `osRelease`: what's in /etc/os-release.
DotNetAdvice adviceForLinux(std::string_view osRelease);
DotNetAdvice adviceForWindows();
DotNetAdvice dotNetAdvice(); // for the system this is

// A notification's text, about the plugin that was needed.
std::string noDotNetText(std::string_view plugin, const DotNetAdvice& advice);

} // namespace osmium::editor
