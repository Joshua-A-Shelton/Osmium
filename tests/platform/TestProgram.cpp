// A small program for the tests of processes and language servers to start. What it
// does depends on its first argument.

#include "core/File.h"
#include "lsp/Message.h"
#include "lsp/Protocol.h"
#include "platform/Platform.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#else
#include <unistd.h>
#endif

using namespace osmium;

namespace {

// Reads what there is, and waits only if there's nothing. 0 at the end.
size_t readInput(char* buffer, size_t size)
{
#if defined(_WIN32)
    int count = _read(0, buffer, static_cast<unsigned>(size));
#else
    ssize_t count = read(STDIN_FILENO, buffer, size);
#endif
    return count > 0 ? static_cast<size_t>(count) : 0;
}

void writeOutput(std::string_view text)
{
    std::fwrite(text.data(), 1, text.size(), stdout);
    std::fflush(stdout);
}

int describe(const std::vector<std::filesystem::path>& arguments)
{
    for (size_t i = 1; i < arguments.size(); ++i)
    {
        writeOutput("[" + pathText(arguments[i]) + "]");
    }
    std::fputs(osmium::pathText(std::filesystem::current_path()).c_str(), stderr);
    return 7;
}

// A language server. For each file it reports one problem, whose message is
// the text it has of it. Some texts make it do something else.
class Server
{
public:
    int run()
    {
        lsp::MessageReader reader;
        char buffer[4096];
        while (size_t length = readInput(buffer, sizeof(buffer)))
        {
            reader.add({buffer, length});
            while (std::optional<std::string> message = reader.next())
            {
                Result<Json> parsed = Json::parse(*message);
                if (!parsed || !handle(*parsed))
                {
                    return parsed ? 0 : 1;
                }
            }
        }
        return 1; // it wasn't told to exit
    }

private:
    static void send(std::string_view json)
    {
        writeOutput(lsp::framed(json));
    }
    static std::string text(const Json* value)
    {
        return value && value->string() ? *value->string() : "";
    }

    void report(const std::string& uri, const Json* version)
    {
        std::string problem = R"({"range":{"start":{"line":0,"character":0},"end":{"line":0,"character":1}},"message":)" +
                              Json(files[uri].text()).write(false) + "}";
        send(R"({"jsonrpc":"2.0","method":"textDocument/publishDiagnostics","params":{"uri":)" + Json(uri).write(false) +
             (version ? ",\"version\":" + version->write(false) : "") + ",\"diagnostics\":[" +
             (version ? problem : "") + "]}}");
    }

    bool handle(const Json& message)
    {
        std::string method = text(message.find("method"));
        const Json* parameters = message.find("params");
        const Json* document = parameters ? parameters->find("textDocument") : nullptr;
        std::string uri = document ? text(document->find("uri")) : "";
        if (method == "initialize")
        {
            send(R"({"jsonrpc":"2.0","id":1,"result":{"capabilities":{"positionEncoding":"utf-8","textDocumentSync":{"openClose":true,"change":2}}}})");
        }
        else if (method == "textDocument/didOpen")
        {
            std::string content = text(document->find("text"));
            if (content == "crash")
            {
                std::fputs("going down\n", stderr);
                std::abort();
            }
            content == "nonsense"  ? writeOutput("Hello, world!\r\n\r\n")
            : content == "invalid" ? send("{")
            : content == "ask"     ? send(R"({"jsonrpc":"2.0","id":"q","method":"strange/request"})")
                                   : void();
            files[uri] = buffer::Rope(content);
            report(uri, document->find("version"));
        }
        else if (method == "textDocument/didChange")
        {
            buffer::Rope& file = files[uri];
            for (const Json& change : *parameters->find("contentChanges")->array())
            {
                size_t start = 0;
                size_t end = file.size();
                if (const Json* range = change.find("range"))
                {
                    auto place = [&](const char* which) {
                        const Json* position = range->find(which);
                        lsp::Position at = {static_cast<size_t>(*position->find("line")->number()),
                                            static_cast<size_t>(*position->find("character")->number())};
                        return lsp::offsetOf(file, at, lsp::PositionEncoding::Utf8);
                    };
                    start = place("start");
                    end = place("end");
                }
                file = file.replaced(start, end, text(change.find("text")));
            }
            report(uri, document->find("version"));
        }
        else if (method == "textDocument/didClose")
        {
            files.erase(uri);
            report(uri, nullptr);
        }
        else if (method.empty()) // the answer to what it asked
        {
            const Json* error = message.find("error");
            send(R"({"jsonrpc":"2.0","method":"window/showMessage","params":{"type":3,"message":)" +
                 Json(text(error ? error->find("message") : nullptr)).write(false) + "}}");
        }
        return method != "exit";
    }

    std::map<std::string, buffer::Rope> files;
};

int run(const std::vector<std::filesystem::path>& arguments)
{
    std::string what = arguments.empty() ? "" : pathText(arguments[0]);
    if (what == "describe")
    {
        return describe(arguments);
    }
    if (what == "server")
    {
        return Server().run();
    }
    if (what == "echo")
    {
        char buffer[4096];
        while (size_t length = readInput(buffer, sizeof(buffer)))
        {
            writeOutput({buffer, length});
        }
        return 0;
    }
    if (what == "sleep")
    {
        std::this_thread::sleep_for(std::chrono::seconds(60));
    }
    if (what == "crash")
    {
        std::abort();
    }
    return 1;
}

} // namespace

int main(int count, char** arguments)
{
#if defined(_WIN32)
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT); // no message box
#endif
    return run(platform::commandLine(count, arguments));
}
