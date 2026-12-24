#pragma once

// A program Osmium starts and talks to through pipes (spec §6.1): a language
// server now, debug adapters and build tools later. Each has one thread here,
// which reads and writes its pipes and sleeps in between (§6.2), so nothing
// waits for the program.
//
// Implemented per system (ProcessLinux.cpp, ProcessWindows.cpp), without SDL.

#include "core/Error.h"

#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace osmium::platform {

struct ProcessCommand
{
    std::string program; // a path, or a name to be looked for on PATH
    std::vector<std::string> arguments;
    std::filesystem::path folder; // that it runs in; empty for ours
};

class Process
{
public:
    // Called on the process's own thread. None is any more once the Process
    // is destroyed.
    struct Host
    {
        std::function<void(std::string_view)> output; // what it wrote, in pieces of any size
        std::function<void(std::string_view)> errors; // the same, to its error output
        // It has ended, and everything it wrote was passed on. Always the
        // last call. The code is what the program returned, or for one that
        // was ended by a signal, that signal's negative number.
        std::function<void(int code)> ended;
    };

    // ErrorCode::NotFound if there's no such program.
    static Result<std::unique_ptr<Process>> start(const ProcessCommand& command, Host host);

    // Ends the program, if it still runs.
    virtual ~Process() = default;

    // Writes to its input, in the background and in order. From any thread.
    virtual void write(std::string text) = 0;
    // No more input: once everything is written, its input ends.
    virtual void closeInput() = 0;
    // Waits until it has ended, but not longer than this. False if it hasn't.
    virtual bool waitForEnd(std::chrono::milliseconds longest) = 0;

protected:
    Process() = default;
};

} // namespace osmium::platform
