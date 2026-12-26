// A small program for the tests of processes and language servers to start. What it
// does depends on its first argument.

#include "core/File.h"
#include "lsp/Message.h"
#include "lsp/Protocol.h"
#include "platform/Platform.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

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

    // A name is defined where it's in the text first, and declared in the
    // first line. What's known about it is the line. A place in a line that
    // begins with "wait" gets no answer until it's cancelled.
    void answer(const std::string& method, const std::string& uri, const Json& message)
    {
        const buffer::Rope& file = files[uri];
        const Json* position = message.find("params")->find("position");
        size_t line = static_cast<size_t>(*position->find("line")->number());
        size_t character = static_cast<size_t>(*position->find("character")->number());
        std::string content = file.text(file.lineStart(line), file.lineEnd(line));
        std::string id = message.find("id")->write(false);
        auto reply = [&](const std::string& result) {
            send(R"({"jsonrpc":"2.0","id":)" + id + ",\"result\":" + result + "}");
        };
        auto place = [&](size_t offset) {
            lsp::Position at = lsp::positionOf(file, offset, lsp::PositionEncoding::Utf8);
            lsp::Range range = {at, {at.line, at.character + 1}};
            return R"({"uri":)" + Json(uri).write(false) + ",\"range\":" + lsp::toJson(range).write(false) + "}";
        };
        if (content.starts_with("wait"))
        {
            return;
        }
        if (method == "textDocument/hover")
        {
            reply(content.starts_with("unknown") ? "null" : R"({"contents":)" + Json(content).write(false) + "}");
        }
        else if (method == "textDocument/completion")
        {
            reply(R"([{"label":)" + Json(content.substr(0, character) + "!").write(false) + "}]");
        }
        else if (method == "textDocument/declaration")
        {
            reply("[" + place(0) + "]");
        }
        else if (size_t defined = file.text().find("def " + content.substr(0, content.find(' ')));
                 defined != std::string::npos && !content.starts_with("def "))
        {
            lsp::Position at = lsp::positionOf(file, defined + 4, lsp::PositionEncoding::Utf8);
            lsp::Range range = {at, {at.line, at.character + content.substr(0, content.find(' ')).size()}};
            reply(R"({"uri":)" + Json(uri).write(false) + ",\"range\":" + lsp::toJson(range).write(false) + "}");
        }
        else
        {
            size_t found = file.text().find(content.substr(character, 1));
            reply(content.starts_with("unknown") ? "null"
                  : content.starts_with("many")  ? "[" + place(0) + "," + place(found) + "]"
                                                 : place(found));
        }
    }

    // For whole words: "decl x" declares x, "def x" defines it, and "impl x"
    // is another definition, that overrides it. They're known in all open
    // files. A name can't begin with a digit.
    struct Word
    {
        std::string uri;
        lsp::Range range;
        std::string before; // the word before it
    };
    std::vector<Word> findWord(const std::string& name) const
    {
        std::vector<Word> found;
        for (const auto& [uri, file] : files)
        {
            std::string all = file.text();
            std::string before;
            for (size_t at = 0; at < all.size();)
            {
                size_t end = at;
                while (end < all.size() && std::isalnum(static_cast<unsigned char>(all[end])))
                {
                    ++end;
                }
                if (end > at && all.substr(at, end - at) == name)
                {
                    found.push_back({uri,
                                     {lsp::positionOf(file, at, lsp::PositionEncoding::Utf8),
                                      lsp::positionOf(file, end, lsp::PositionEncoding::Utf8)},
                                     before});
                }
                before = end > at ? all.substr(at, end - at) : before;
                at = std::max(end, at + 1);
            }
        }
        return found;
    }
    void answerWord(const std::string& method, const std::string& uri, const Json& message)
    {
        const Json& parameters = *message.find("params");
        const Json* position = parameters.find("position");
        const buffer::Rope& file = files[uri];
        std::string all = file.text();
        size_t start = lsp::offsetOf(file,
                                     {static_cast<size_t>(*position->find("line")->number()),
                                      static_cast<size_t>(*position->find("character")->number())},
                                     lsp::PositionEncoding::Utf8);
        size_t end = start;
        auto isLetter = [&](size_t at) { return at < all.size() && std::isalnum(static_cast<unsigned char>(all[at])); };
        while (start > 0 && isLetter(start - 1))
        {
            --start;
        }
        while (isLetter(end))
        {
            ++end;
        }
        std::string id = message.find("id")->write(false);
        std::vector<Word> words = findWord(all.substr(start, end - start));
        if (method == "textDocument/symbolInfo")
        {
            send(R"({"jsonrpc":"2.0","id":)" + id + R"(,"result":[{"usr":")" +
                 (all.starts_with("local") ? "c:a.cpp@12@F@f#@x" : "c:@F@f#") + "\"}]}");
            return;
        }
        if (method == "textDocument/rename")
        {
            std::string name = text(parameters.find("newName"));
            if (name.empty() || std::isdigit(static_cast<unsigned char>(name[0])))
            {
                send(R"({"jsonrpc":"2.0","id":)" + id + R"(,"error":{"code":-32001,"message":"not a name"}})");
                return;
            }
            Json::Object changes;
            for (const Word& word : words)
            {
                auto of = std::ranges::find(changes, word.uri, [](const auto& each) { return each.first; });
                if (of == changes.end())
                {
                    changes.emplace_back(word.uri, Json(Json::Array()));
                    of = changes.end() - 1;
                }
                Json::Array edits = *of->second.array();
                edits.push_back(Json(Json::Object{{"range", lsp::toJson(word.range)}, {"newText", Json(name)}}));
                of->second = Json(std::move(edits));
            }
            Json result(Json::Object{{"changes", Json(std::move(changes))}});
            send(R"({"jsonrpc":"2.0","id":)" + id + ",\"result\":" + result.write(false) + "}");
            return;
        }
        bool withDeclarations = method == "textDocument/references" &&
                    *parameters.find("context")->find("includeDeclaration")->boolean();
        Json::Array places;
        for (const Word& word : words)
        {
            bool isDeclaration = word.before == "decl" || word.before == "def" || word.before == "impl";
            bool isWanted = method == "textDocument/references" ? withDeclarations || !isDeclaration : word.before == "impl";
            if (isWanted)
            {
                places.push_back(Json(Json::Object{{"uri", Json(word.uri)}, {"range", lsp::toJson(word.range)}}));
            }
        }
        send(R"({"jsonrpc":"2.0","id":)" + id + ",\"result\":" + Json(std::move(places)).write(false) + "}");
    }

    static void sendProgress(std::string_view kind)
    {
        send(R"({"jsonrpc":"2.0","method":"$/progress","params":{"token":"backgroundIndexProgress","value":{"kind":")" +
             std::string(kind) + "\"}}}");
    }

    bool handle(const Json& message)
    {
        std::string method = text(message.find("method"));
        const Json* parameters = message.find("params");
        const Json* document = parameters ? parameters->find("textDocument") : nullptr;
        std::string uri = document ? text(document->find("uri")) : "";
        if (method == "initialize")
        {
            send(R"({"jsonrpc":"2.0","id":1,"result":{"capabilities":{"positionEncoding":"utf-8","textDocumentSync":{"openClose":true,"change":2},"definitionProvider":true,"declarationProvider":true,"hoverProvider":true,"referencesProvider":true,"implementationProvider":true,"renameProvider":{"prepareProvider":true},"completionProvider":{"triggerCharacters":[".",":"]}}}})");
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
            if (content.starts_with("index")) // until it's edited
            {
                sendProgress("begin");
                sendProgress("report");
            }
            files[uri] = buffer::Rope(content);
            report(uri, document->find("version"));
        }
        else if (method == "textDocument/didChange")
        {
            buffer::Rope& file = files[uri];
            if (file.text().starts_with("index"))
            {
                sendProgress("end");
            }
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
        else if (method == "textDocument/definition" || method == "textDocument/declaration" ||
                 method == "textDocument/hover" || method == "textDocument/completion")
        {
            answer(method, uri, message);
        }
        else if (method == "textDocument/references" || method == "textDocument/implementation" ||
                 method == "textDocument/rename" || method == "textDocument/symbolInfo")
        {
            answerWord(method, uri, message);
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
    if (what.empty()) // takes everything, and says nothing
    {
        char buffer[4096];
        while (readInput(buffer, sizeof(buffer)))
        {
        }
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
