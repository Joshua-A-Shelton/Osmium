#include "core/Log.h"

#include <print>
#include <cstdio>

namespace osmium {

void writeLog(LogLevel level, std::string_view message)
{
    const char* prefix = "info";
    switch (level)
    {
    case LogLevel::Info:
        prefix = "info";
        break;
    case LogLevel::Warning:
        prefix = "warning";
        break;
    case LogLevel::Error:
        prefix = "error";
        break;
    }
    std::println(stderr, "[osmium] {}: {}", prefix, message);
}

} // namespace osmium
