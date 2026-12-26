using System.IO.Pipelines;
using System.Text.Json.Nodes;
using Osmium.PluginHost;
using Xunit;

namespace Osmium.Plugins.Tests;

/// <summary>The host as Osmium sees it, with the plugin in tests/plugins/hello.</summary>
public sealed class HostTests : IDisposable
{
    private static readonly string Hello = Path.Combine(AppContext.BaseDirectory, "hello", "Hello.dll");

    private readonly Pipe _toHost = new();
    private readonly Pipe _fromHost = new();
    private readonly Connection _osmium;
    private readonly Task<int> _host;
    private long _lastRequest;

    public HostTests()
    {
        Connection connection = new(_toHost.Reader.AsStream(), _fromHost.Writer.AsStream());
        _host = Task.Run(() => new Host(connection).Run());
        _osmium = new Connection(_fromHost.Reader.AsStream(), _toHost.Writer.AsStream());
    }

    public void Dispose()
    {
        _toHost.Writer.Complete();
        Assert.True(_host.Wait(TimeSpan.FromSeconds(20)));
    }

    // The answer: "ok", or the error's text. What comes before it is added to `before`.
    private string Ask(string method, JsonObject parameters, List<JsonObject>? before = null)
    {
        long id = ++_lastRequest;
        _ = _osmium.Request(method, parameters); // numbered in the same way
        while (_osmium.Read() is { } message)
        {
            if (message["method"] is null)
            {
                Assert.Equal(id, (long)message["id"]!);
                return (string?)message["error"]?["message"] ?? "ok";
            }
            if (message["id"] is { } asked)
            {
                _osmium.Answer(asked, null);
            }
            before?.Add(message);
        }
        return "it has ended";
    }

    private string Start(string assembly, params string[] commands) => Ask("plugin/start", new JsonObject
    {
        ["plugin"] = "hello",
        ["assembly"] = assembly,
        ["commands"] = new JsonArray([.. commands.Select(command => JsonValue.Create(command))]),
    });

    private string Run(string command, List<JsonObject>? before = null) =>
        Ask("command/run", new JsonObject { ["plugin"] = "hello", ["command"] = command }, before);

    [Fact]
    public void RunsCommands()
    {
        Assert.Equal("ok", Start(Hello, "hello.greet"));
        List<JsonObject> messages = [];
        Assert.Equal("ok", Run("hello.greet", messages));
        JsonNode notice = messages.Single(message => (string)message["method"]! == "notice/show")["params"]!;
        Assert.Equal("hello", (string)notice["plugin"]!);
        Assert.Equal("Hello!", (string)notice["text"]!);
        Assert.Equal("ok", Run("hello.greet"));
    }

    [Fact]
    public void SaysWhatFailed()
    {
        Assert.Equal("the plugin isn't running.", Run("hello.greet"));
        Assert.Equal("Nowhere.dll wasn't found.", Start(Path.Combine(AppContext.BaseDirectory, "Nowhere.dll")));
        Assert.Equal("xunit.v3.assert.dll has no class derived from Plugin.",
            Start(Path.Combine(AppContext.BaseDirectory, "xunit.v3.assert.dll")));
        Assert.Equal("ok", Start(Hello)); // after a start that failed
        Assert.Equal("the plugin is running already.", Start(Hello));
        List<JsonObject> messages = [];
        Assert.Equal("this always fails", Run("hello.fail", messages));
        JsonNode log = messages.Single(message => (string)message["method"]! == "log")["params"]!;
        Assert.Contains("HelloPlugin.cs", (string)log["text"]!);
        Assert.Equal("the plugin doesn't say what this command does.", Run("hello.missing"));
        Assert.Equal("unknown request: dance", Ask("dance", []));
    }

    [Fact]
    public void StartsAgainAfterStopping()
    {
        Assert.Equal("ok", Start(Hello));
        Assert.Equal("ok", Ask("plugin/stop", new JsonObject { ["plugin"] = "hello" }));
        Assert.Equal("the plugin isn't running.", Run("hello.greet"));
        Assert.Equal("ok", Start(Hello));
        Assert.Equal("ok", Run("hello.greet"));
    }

    [Fact]
    public void AnswersAtTheBeginning() => Assert.Equal("ok", Ask("initialize", new JsonObject { ["version"] = 1 }));
}
