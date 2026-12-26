#include "editor/PluginHost.h"

#include "core/File.h"
#include "core/Log.h"
#include "lsp/Message.h"

#include <format>
#include <optional>
#include <utility>

namespace osmium::editor {

namespace {

constexpr double protocolVersion = 1; // Host.ProtocolVersion in Host.cs
constexpr size_t errorsKept = 2000;   // bytes

// How the program that .NET puts before osmium-plugin-host.dll ends when it
// finds no .NET at all, or none that will do. Linux only gives the last byte.
constexpr uint32_t noDotNet = 0x80008083;
constexpr uint32_t noFittingDotNet = 0x80008096;

bool isNoRuntime(int code)
{
    auto is = [&](uint32_t failure) {
        return static_cast<uint32_t>(code) == failure || static_cast<uint32_t>(code) == (failure & 0xFF);
    };
    return is(noDotNet) || is(noFittingDotNet);
}

std::string text(const Json* object, std::string_view key)
{
    const Json* value = object ? object->find(key) : nullptr;
    return value && value->string() ? *value->string() : "";
}

bool flag(const Json* object, std::string_view key)
{
    const Json* value = object ? object->find(key) : nullptr;
    return value && value->boolean() && *value->boolean();
}

} // namespace

struct PluginHost::Reading
{
    lsp::MessageReader reader;
    bool broken = false;
    std::string lastErrors;
};

PluginHost::PluginHost(Host itsHost)
    : host(std::move(itsHost))
    , alive(std::make_shared<bool>(true))
{}

PluginHost::~PluginHost() = default; // the process goes first, so its thread is done

Result<std::unique_ptr<PluginHost>> PluginHost::start(const std::filesystem::path& program, Host host)
{
    std::unique_ptr<PluginHost> started(new PluginHost(std::move(host)));
    auto post = [toMainThread = started->host.toMainThread, alive = std::weak_ptr(started->alive),
                 self = started.get()](std::function<void(PluginHost&)> task) {
        toMainThread([alive, self, task = std::move(task)] {
            if (!alive.expired() && !self->ended)
            {
                task(*self);
            }
        });
    };
    auto reading = std::make_shared<Reading>();
    auto output = [reading, post](std::string_view received) {
        if (reading->broken)
        {
            return;
        }
        reading->reader.add(received);
        while (std::optional<std::string> message = reading->reader.next())
        {
            Result<Json> parsed = Json::parse(*message);
            if (!parsed)
            {
                reading->broken = true;
                post([why = parsed.error().message](PluginHost& self) {
                    self.end(End::Crashed, "it sent a message that isn't valid: " + why);
                });
                return;
            }
            auto shared = std::make_shared<Json>(std::move(*parsed)); // as a task can be copied
            post([shared](PluginHost& self) { self.receive(*shared); });
        }
        if (reading->reader.isBroken())
        {
            reading->broken = true;
            post([](PluginHost& self) { self.end(End::Crashed, "it sent something that isn't a message"); });
        }
    };
    auto errors = [reading](std::string_view received) {
        reading->lastErrors += received;
        if (reading->lastErrors.size() > 2 * errorsKept)
        {
            reading->lastErrors.erase(0, reading->lastErrors.size() - errorsKept);
        }
    };
    auto hasEnded = [reading, post](int code) {
        post([how = Ended{code, std::move(reading->lastErrors)}](PluginHost& self) { self.processEnded(how); });
    };
    Result<std::unique_ptr<platform::Process>> process =
        platform::Process::start({pathText(program), {}, {}}, {.output = output, .errors = errors, .ended = hasEnded});
    if (!process)
    {
        return std::unexpected(process.error());
    }
    started->process = std::move(*process);
    started->request("initialize", {{"version", Json(protocolVersion)}},
                     [self = started.get()](const Result<Json>& result) {
                         const Json* version = result ? result->find("version") : nullptr;
                         if (!version || !version->number() || *version->number() != protocolVersion)
                         {
                             self->end(End::Crashed, "it belongs to another version of Osmium");
                             return;
                         }
                         self->hasAnswered = true;
                     });
    return started;
}

// --- From the host ----------------------------------------------------------------

void PluginHost::processEnded(const Ended& how)
{
    if (stopping)
    {
        end(End::Stopped, "");
    }
    else if (!hasAnswered && isNoRuntime(how.code))
    {
        end(End::NoRuntime, how.lastErrors);
    }
    else
    {
        end(End::Crashed, how.lastErrors.empty() ? std::format("it ended with code {}", how.code)
                                                 : std::format("it ended with code {}. Its last messages were:\n{}",
                                                               how.code, how.lastErrors));
    }
}

void PluginHost::receive(const Json& message)
{
    const Json* id = message.find("id");
    const Json* method = message.find("method");
    if (!method || !method->string())
    {
        auto found = id && id->number() ? requests.find(static_cast<int64_t>(*id->number())) : requests.end();
        if (found == requests.end())
        {
            return;
        }
        Answer answer = std::move(found->second);
        requests.erase(found);
        const Json* error = message.find("error");
        const Json* result = message.find("result");
        answer(error ? Result<Json>(fail(ErrorCode::Unsupported, text(error, "message"))) : result ? *result : Json());
        return;
    }
    const std::string& name = *method->string();
    const Json* parameters = message.find("params");
    std::string plugin = text(parameters, "plugin");
    if (name == "log")
    {
        const Json* level = parameters ? parameters->find("level") : nullptr;
        double number = level && level->number() ? *level->number() : 0;
        std::string line = std::format("{}: {}", plugin.empty() ? "plugins" : plugin, text(parameters, "text"));
        writeLog(number >= 2 ? LogLevel::Error : number >= 1 ? LogLevel::Warning : LogLevel::Info, line);
    }
    else if (stopping)
    {
        // Only what's said last is still of interest.
    }
    else if (name == "plugin/crashing")
    {
        host.crashing(plugin);
    }
    else if (name == "plugin/stuck" || name == "plugin/responds")
    {
        host.stuck(plugin, name == "plugin/stuck");
    }
    else if (id && name == "notice/show")
    {
        send({{"id", *id}, {"result", Json()}}); // first, as this may be gone afterwards
        host.notice(plugin, text(parameters, "text"), flag(parameters, "isError"));
    }
    else if (id) // a request has to be answered, whatever it is
    {
        send(
            {{"id", *id}, {"error", Json(Json::Object{{"code", Json(-32601.0)}, {"message", Json("not supported")}})}});
    }
}

// It's over: nothing is to be done here afterwards, as this may be gone.
void PluginHost::end(End how, std::string reason)
{
    ended = true;
    auto tell = host.ended;
    tell(how, reason);
}

// --- To the host ------------------------------------------------------------------

void PluginHost::send(Json::Object message)
{
    message.insert(message.begin(), {"jsonrpc", Json("2.0")});
    process->write(lsp::framed(Json(std::move(message)).write(false)));
}

void PluginHost::request(std::string_view method, Json::Object parameters, Answer answer)
{
    requests.emplace(++lastRequest, std::move(answer));
    send({{"id", Json(static_cast<double>(lastRequest))},
          {"method", Json(method)},
          {"params", Json(std::move(parameters))}});
}

void PluginHost::stop()
{
    if (!stopping && !ended)
    {
        stopping = true;
        requests.clear();
        process->closeInput();
    }
}

} // namespace osmium::editor
