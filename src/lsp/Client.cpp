#include "lsp/Client.h"

#include <algorithm>
#include <format>
#include <iterator>
#include <utility>

namespace osmium::lsp {

namespace {

constexpr size_t errorsKept = 2000; // bytes
constexpr double methodNotFound = -32601;

Json object(Json::Object members)
{
    return Json(std::move(members));
}

Json document(const std::filesystem::path& file)
{
    return object({{"uri", Json(uriOf(file))}});
}

} // namespace

Client::Client(Host clientHost) : host(std::move(clientHost)), alive(std::make_shared<bool>(true))
{
}

Client::~Client() = default; // the process goes first, so its thread is done

Result<std::unique_ptr<Client>> Client::start(const platform::ProcessCommand& command, const std::filesystem::path& root,
                                              Host host)
{
    std::unique_ptr<Client> client(new Client(std::move(host)));
    auto reading = std::make_shared<Reading>();
    auto post = [toMainThread = client->host.toMainThread, alive = std::weak_ptr(client->alive),
                 self = client.get()](Incoming incoming) {
        auto shared = std::make_shared<Incoming>(std::move(incoming)); // as a task can be copied
        toMainThread([alive, self, shared] {
            if (!alive.expired())
            {
                self->receive(std::move(*shared));
            }
        });
    };
    Result<std::unique_ptr<platform::Process>> process = platform::Process::start(
        command, {
                     .output =
                         [reading, post](std::string_view text) {
                             if (reading->broken)
                             {
                                 return;
                             }
                             reading->reader.add(text);
                             while (std::optional<std::string> message = reading->reader.next())
                             {
                                 post(parse(*message));
                             }
                             if (reading->reader.isBroken())
                             {
                                 reading->broken = true;
                                 post(Broken{"it doesn't speak the Language Server Protocol"});
                             }
                         },
                     .errors =
                         [reading](std::string_view text) {
                             reading->lastErrors += text;
                             if (reading->lastErrors.size() > 2 * errorsKept)
                             {
                                 reading->lastErrors.erase(0, reading->lastErrors.size() - errorsKept);
                             }
                         },
                     .ended = [reading, post](int code) { post(Ended{code, std::move(reading->lastErrors)}); },
                 });
    if (!process)
    {
        return std::unexpected(process.error());
    }
    client->process = std::move(*process);
    client->request("initialize", initializeParameters(root), [self = client.get()](const Result<Json>& result) {
        if (!result)
        {
            self->end(result.error().message);
            return;
        }
        self->itsCapabilities = readCapabilities(*result);
        self->state = State::Ready;
        self->notify("initialized", object({}));
        self->host.ready();
    });
    return client;
}

// --- From the server --------------------------------------------------------------

Client::Incoming Client::parse(const std::string& message)
{
    Result<Json> parsed = Json::parse(message);
    if (!parsed)
    {
        return Broken{std::format("it sent a message that isn't valid: {}", parsed.error().message)};
    }
    const Json* method = parsed->find("method");
    const Json* parameters = parsed->find("params");
    if (method && method->string() && *method->string() == "textDocument/publishDiagnostics" && parameters)
    {
        if (std::optional<PublishedDiagnostics> published = readDiagnostics(*parameters))
        {
            return std::move(*published);
        }
    }
    return Message{std::move(*parsed)};
}

void Client::receive(Incoming incoming)
{
    if (state == State::Ended)
    {
        return;
    }
    if (auto* ended = std::get_if<Ended>(&incoming))
    {
        end(state == State::Stopping ? ""
            : ended->lastErrors.empty()
                ? std::format("it ended with code {}", ended->code)
                : std::format("it ended with code {}. Its last messages were:\n{}", ended->code, ended->lastErrors));
    }
    else if (auto* broken = std::get_if<Broken>(&incoming))
    {
        end(state == State::Stopping ? "" : broken->why);
    }
    else if (state == State::Stopping)
    {
        // It's too late for anything else.
    }
    else if (auto* published = std::get_if<PublishedDiagnostics>(&incoming))
    {
        host.diagnostics(std::move(*published));
    }
    else
    {
        receive(std::get<Message>(incoming).content);
    }
}

void Client::receive(const Json& message)
{
    const Json* id = message.find("id");
    const Json* method = message.find("method");
    if (method && method->string())
    {
        const std::string& name = *method->string();
        const Json* parameters = message.find("params");
        if (name == "window/showMessage" && parameters)
        {
            const Json* type = parameters->find("type");
            const Json* text = parameters->find("message");
            if (type && type->number() && text && text->string())
            {
                host.message(static_cast<Severity>(static_cast<int>(*type->number())), *text->string());
            }
        }
        else if (name == "$/progress" && parameters)
        {
            const Json* work = parameters->find("token");
            const Json* value = parameters->find("value");
            const Json* kind = value ? value->find("kind") : nullptr;
            if (host.progress && work && work->string() && kind && kind->string() && *kind->string() != "report")
            {
                host.progress(*work->string(), *kind->string() == "end");
            }
        }
        else if (id && (name == "client/registerCapability" || name == "client/unregisterCapability" ||
                        name == "window/workDoneProgress/create"))
        {
            send({{"id", *id}, {"result", Json()}});
        }
        else if (id) // a request has to be answered, whatever it is
        {
            send({{"id", *id},
                  {"error", object({{"code", Json(methodNotFound)}, {"message", Json("not supported")}})}});
        }
        return;
    }
    auto found = id && id->number() ? requests.find(static_cast<int64_t>(*id->number())) : requests.end();
    if (found == requests.end())
    {
        return;
    }
    Answer answer = std::move(found->second);
    requests.erase(found);
    if (const Json* error = message.find("error"))
    {
        const Json* text = error->find("message");
        answer(fail(ErrorCode::Unsupported, text && text->string() ? *text->string() : "the server gave no reason"));
        return;
    }
    const Json* result = message.find("result");
    answer(result ? *result : Json());
}

// It's over: nothing is to be done here afterwards, as this may be gone.
void Client::end(std::string reason)
{
    state = State::Ended;
    auto tell = host.ended;
    tell(std::move(reason));
}

// --- To the server ----------------------------------------------------------------

void Client::send(Json::Object message)
{
    message.insert(message.begin(), {"jsonrpc", Json("2.0")});
    process->write(framed(Json(std::move(message)).write(false)));
}

void Client::notify(std::string_view method, Json parameters)
{
    send({{"method", Json(method)}, {"params", std::move(parameters)}});
}

void Client::request(std::string_view method, Json parameters, Answer answer)
{
    requests.emplace(++lastRequest, std::move(answer));
    Json::Object message = {{"id", Json(static_cast<double>(lastRequest))}, {"method", Json(method)}};
    if (!parameters.isNull())
    {
        message.emplace_back("params", std::move(parameters));
    }
    send(std::move(message));
}

void Client::opened(const std::filesystem::path& file, std::string_view language, int64_t version, std::string text)
{
    notify("textDocument/didOpen", object({{"textDocument", object({
                                                                {"uri", Json(uriOf(file))},
                                                                {"languageId", Json(language)},
                                                                {"version", Json(static_cast<double>(version))},
                                                                {"text", Json(validText(std::move(text)))},
                                                            })}}));
}

void Client::changed(const std::filesystem::path& file, int64_t version, std::span<const TextChange> changes)
{
    Json::Array list;
    for (const TextChange& change : changes)
    {
        Json::Object item;
        if (change.range)
        {
            item.emplace_back("range", toJson(*change.range));
        }
        item.emplace_back("text", Json(validText(change.text)));
        list.push_back(object(std::move(item)));
    }
    notify("textDocument/didChange",
           object({
               {"textDocument", object({{"uri", Json(uriOf(file))}, {"version", Json(static_cast<double>(version))}})},
               {"contentChanges", Json(std::move(list))},
           }));
}

void Client::saved(const std::filesystem::path& file)
{
    notify("textDocument/didSave", object({{"textDocument", document(file)}}));
}

void Client::closed(const std::filesystem::path& file)
{
    notify("textDocument/didClose", object({{"textDocument", document(file)}}));
}

int64_t Client::ask(std::string_view method, const std::filesystem::path& file, Position position, Json::Object more,
                    Answer answer)
{
    Json::Object parameters = {{"textDocument", document(file)}, {"position", toJson(position)}};
    std::ranges::move(more, std::back_inserter(parameters));
    request(method, Json(std::move(parameters)), std::move(answer));
    return lastRequest;
}

void Client::cancel(int64_t question)
{
    if (requests.erase(question) > 0 && state == State::Ready)
    {
        notify("$/cancelRequest", object({{"id", Json(static_cast<double>(question))}}));
    }
}

void Client::stop()
{
    if (state == State::Stopping || state == State::Ended)
    {
        return;
    }
    state = State::Stopping;
    requests.clear();
    // Without waiting for the answer to the first: servers take both in order.
    request("shutdown", Json(), [](const Result<Json>&) {});
    send({{"method", Json("exit")}});
    process->closeInput();
}

} // namespace osmium::lsp
