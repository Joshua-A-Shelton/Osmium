#pragma once

// One running language server (spec §8.1): starts it, agrees with it on how
// to talk, and passes messages between it and the main thread. Which servers
// run, and what happens when one crashes, is LanguageServers' (editor).
//
// Messages are read and parsed on the process's thread; everything here is
// called, and calls back, on the main thread.

#include "core/Error.h"
#include "core/Json.h"
#include "lsp/Message.h"
#include "lsp/Protocol.h"
#include "platform/Process.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <variant>

namespace osmium::lsp {

// An edit to a text the server has. `text` takes the place of what was at
// `range` before; without one, it's the whole text.
struct TextChange
{
    std::optional<Range> range;
    std::string text;
};

class Client
{
public:
    struct Host
    {
        // Runs something on the main thread, soon. From any thread.
        std::function<void(std::function<void()>)> toMainThread;
        // The server is there: files can be opened now.
        std::function<void()> ready;
        std::function<void(PublishedDiagnostics)> diagnostics;
        std::function<void(Severity, std::string)> message; // to show to the user
        // Work that takes a while, which the server has this name for, has
        // begun or is over. May be null.
        std::function<void(const std::string& work, bool isOver)> progress = {};
        // It has ended: by itself, for this reason, or because of stop(), and
        // then it's empty. The client can be destroyed from here.
        std::function<void(std::string reason)> ended;
    };

    // `root` is the folder that's open, or empty.
    static Result<std::unique_ptr<Client>> start(const platform::ProcessCommand& command,
                                                 const std::filesystem::path& root, Host host);
    ~Client(); // ends the server, if it still runs
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    bool isReady() const // and not stopped
    {
        return state == State::Ready;
    }
    const ServerCapabilities& capabilities() const // once it's ready
    {
        return itsCapabilities;
    }

    // --- Files; only while it's ready ---
    // Every version of a text has a higher number than the one before.
    void opened(const std::filesystem::path& file, std::string_view language, int64_t version, std::string text);
    void changed(const std::filesystem::path& file, int64_t version, std::span<const TextChange> changes);
    void saved(const std::filesystem::path& file);
    void closed(const std::filesystem::path& file);

    // --- Questions about a place in a file; the same ---
    using Answer = std::function<void(Result<Json>)>;
    // Such as "textDocument/hover". `more` is added to the parameters. The
    // answer isn't called if the server ends before it has one. Returns a
    // number for cancel().
    int64_t ask(std::string_view method, const std::filesystem::path& file, Position position, Json::Object more,
                Answer answer);
    void cancel(int64_t question); // its answer isn't called; it may have been already

    // Asks it to end, in the way the protocol has it. Host::ended follows.
    void stop();
    bool waitForEnd(std::chrono::milliseconds longest)
    {
        return process->waitForEnd(longest);
    }

private:
    enum class State
    {
        Starting,
        Ready,
        Stopping,
        Ended,
    };

    // What the process's thread makes of the server's output.
    struct Message // anything that isn't one of these
    {
        Json content;
    };
    struct Broken // it isn't the protocol
    {
        std::string why;
    };
    struct Ended
    {
        int code;
        std::string lastErrors; // what it wrote last to its error output
    };
    using Incoming = std::variant<PublishedDiagnostics, Message, Broken, Ended>;
    static Incoming parse(const std::string& message);
    // Belongs to the process's thread.
    struct Reading
    {
        MessageReader reader;
        std::string lastErrors;
        bool broken = false;
    };

    Client(Host host);
    void receive(Incoming incoming);
    void receive(const Json& message);
    void notify(std::string_view method, Json parameters);
    void request(std::string_view method, Json parameters, Answer answer);
    void send(Json::Object message);
    void end(std::string reason);

    Host host;
    State state = State::Starting;
    ServerCapabilities itsCapabilities;
    int64_t lastRequest = 0;
    std::map<int64_t, Answer> requests; // that weren't answered yet
    std::shared_ptr<bool> alive;        // what's posted to the main thread checks whether we're still here
    std::unique_ptr<platform::Process> process;
};

} // namespace osmium::lsp
