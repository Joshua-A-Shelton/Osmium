#pragma once

// Minimal logging: one line per message on stderr, with a severity prefix.
// Format strings are checked at compile time (std::format_string), so a
// mismatched argument is a build error rather than a crash.

#include <format>
#include <string_view>
#include <utility>

namespace osmium {

enum class LogLevel
{
    Info,
    Warning,
    Error,
};

// Writes one already-formatted line. The templates below format and call it,
// so the formatting code is generated per call site but the output code isn't.
void writeLog(LogLevel level, std::string_view message);

template <class... Args>
void logInfo(std::format_string<Args...> format, Args&&... args)
{
    writeLog(LogLevel::Info, std::format(format, std::forward<Args>(args)...));
}

template <class... Args>
void logWarning(std::format_string<Args...> format, Args&&... args)
{
    writeLog(LogLevel::Warning, std::format(format, std::forward<Args>(args)...));
}

template <class... Args>
void logError(std::format_string<Args...> format, Args&&... args)
{
    writeLog(LogLevel::Error, std::format(format, std::forward<Args>(args)...));
}

} // namespace osmium
