#pragma once

// The running plugin host (spec §9.2): starts osmium-plugin-host, and passes
// messages between it and the main thread. Which plugins run in it, and what
// happens when it crashes, is Plugins'.
//
// The messages are listed in src/plugins/osmium-plugin-host/Host.cs. They're
// read and parsed on the process's thread; everything here is called, and
// calls back, on the main thread.

#include "core/Error.h"
#include "core/Json.h"
#include "platform/Process.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>

namespace osmium::editor {

class PluginHost
{
public:
    enum class End
    {
        Stopped, // it was told to
        Crashed,
        NoRuntime, // .NET is missing, or too old
    };
    struct Host
    {
        // Runs something on the main thread, soon. From any thread.
        std::function<void(std::function<void()>)> toMainThread;
        std::function<void(const std::string& plugin, const std::string& text, bool isError)> notice;
        // A plugin lets nothing else of its own run, or does again.
        std::function<void(const std::string& plugin, bool isStuck)> stuck;
        // It's about to crash because of this plugin.
        std::function<void(const std::string& plugin)> crashing;
        // It has ended. It can be destroyed from here.
        std::function<void(End end, const std::string& reason)> ended;
    };
    // An answer: an error's message is what the host said.
    using Answer = std::function<void(const Result<Json>&)>;

    static Result<std::unique_ptr<PluginHost>> start(const std::filesystem::path& program, Host host);
    ~PluginHost(); // ends it, if it still runs
    PluginHost(const PluginHost&) = delete;
    PluginHost& operator=(const PluginHost&) = delete;

    // Can be used at once: what's sent waits until the host is there.
    void request(std::string_view method, Json::Object parameters, Answer answer);
    // Lets plugins end what they do. What's still asked gets no answer.
    void stop();
    bool hasEnded() const
    {
        return ended;
    }
    bool waitForEnd(std::chrono::milliseconds longest)
    {
        return process->waitForEnd(longest);
    }

private:
    struct Ended
    {
        int code = 0;
        std::string lastErrors;
    };
    struct Reading; // the process's thread's

    explicit PluginHost(Host host);
    void receive(const Json& message);
    void processEnded(const Ended& how);
    void end(End how, std::string reason);
    void send(Json::Object message);

    Host host;
    bool hasAnswered = false; // so .NET is there
    bool stopping = false;
    bool ended = false;
    int64_t lastRequest = 0;
    std::map<int64_t, Answer> requests;
    std::shared_ptr<bool> alive; // for what's on its way to the main thread
    std::unique_ptr<platform::Process> process;
};

} // namespace osmium::editor
