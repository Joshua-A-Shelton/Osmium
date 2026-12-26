using System.IO.Pipelines;
using System.Runtime.Loader;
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
        ["settings"] = new JsonObject { ["hello.greeting"] = "Hello!" },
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
    public void TellsOfChangedSettings()
    {
        Assert.Equal("ok", Start(Hello));
        List<JsonObject> messages = [];
        JsonObject changed = new()
        {
            ["plugin"] = "hello",
            ["settings"] = new JsonObject { ["hello.greeting"] = "Hi!" },
        };
        Assert.Equal("ok", Ask("settings/changed", changed, messages));
        Assert.Contains(messages, message => $"{message["params"]!["text"]}" == "changed: hello.greeting");
        messages.Clear();
        Assert.Equal("ok", Run("hello.greet", messages));
        Assert.Contains(messages, message => $"{message["params"]!["text"]}" == "Hi!");
    }

    [Fact]
    public async Task StopsWhatIsRunning()
    {
        Assert.Equal("ok", Start(Hello));
        Task<JsonNode?> waits = _osmium.Request("command/run",
            new JsonObject { ["plugin"] = "hello", ["command"] = "hello.wait" });
        ++_lastRequest;
        _ = _osmium.Request("plugin/stop", new JsonObject { ["plugin"] = "hello" });
        ++_lastRequest;
        List<string> texts = [];
        for (int answers = 0; answers < 2;)
        {
            JsonObject message = _osmium.Read()!;
            if (message["method"] is null)
            {
                Assert.Null(message["error"]);
                _osmium.Answered(message);
                ++answers;
            }
            texts.Add($"{message["params"]?["text"]}");
        }
        await waits;
        Assert.Contains("no longer waiting", texts);
    }

    [Fact]
    public void UnloadsWhatWasStopped()
    {
        const string Name = "unloaded"; // no other test's
        for (int i = 0; i < 5; ++i)
        {
            Assert.Equal("ok", Ask("plugin/start", new JsonObject { ["plugin"] = Name, ["assembly"] = Hello }));
            Assert.Equal("ok", Ask("command/run", new JsonObject { ["plugin"] = Name, ["command"] = "hello.wave" }));
            Assert.Equal("ok", Ask("plugin/stop", new JsonObject { ["plugin"] = Name }));
        }
        int left = 5;
        for (int i = 0; i < 50 && left > 0; ++i)
        {
            GC.Collect();
            GC.WaitForPendingFinalizers();
            Thread.Sleep(10);
            left = AssemblyLoadContext.All.Count(context => context.Name == Name);
        }
        Assert.Equal(0, left);
    }

    [Fact]
    public void AnswersAtTheBeginning() => Assert.Equal("ok", Ask("initialize", new JsonObject { ["version"] = 1 }));
}
