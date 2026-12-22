#include "platform/Platform.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <shellapi.h>
#endif

namespace osmium::platform {

std::vector<std::filesystem::path> commandLine([[maybe_unused]] int argc, [[maybe_unused]] char** argv)
{
#if defined(_WIN32)
    // argv has lost every character that's not in the system's code page.
    std::vector<std::filesystem::path> arguments;
    int count = 0;
    if (wchar_t** wide = CommandLineToArgvW(GetCommandLineW(), &count))
    {
        for (int i = 1; i < count; ++i)
        {
            arguments.emplace_back(wide[i]);
        }
        LocalFree(wide);
    }
    return arguments;
#else
    return argc > 1 ? std::vector<std::filesystem::path>(argv + 1, argv + argc) : std::vector<std::filesystem::path>();
#endif
}

} // namespace osmium::platform
