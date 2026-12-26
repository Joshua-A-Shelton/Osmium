using Xunit;

namespace Osmium.Plugins.Tests;

public sealed class CommandsTests
{
    private sealed class Recorder : IEditorConnection
    {
        public List<string> Lines { get; } = [];

        public Task Notify(string text, bool isError)
        {
            Lines.Add($"{(isError ? "error" : "notice")}: {text}");
            return Task.CompletedTask;
        }

        void IEditorConnection.Log(LogLevel level, string text) => Lines.Add($"{level}: {text}");
    }

    private readonly Recorder _recorder = new();
    private readonly Editor _editor;

    public CommandsTests() => _editor = new Editor(_recorder, new HashSet<string> { "a.one", "a.two" },
        new Dictionary<string, object>(), CancellationToken.None);

    [Fact]
    public async Task RunsWhatWasAdded()
    {
        _editor.Commands.Add("a.one", editor => editor.Notify("one"));
        _editor.Commands.Add("a.two", editor => editor.Log.Info("two"));
        await _editor.Commands.Find("a.one")!(_editor);
        await _editor.Commands.Find("a.two")!(_editor);
        Assert.Null(_editor.Commands.Find("a.three"));
        Assert.Equal(["notice: one", "Info: two"], _recorder.Lines);
    }

    [Fact]
    public void NoticesMistakes()
    {
        _editor.Commands.Add("a.one", _ => { });
        Assert.Throws<ArgumentException>(() => _editor.Commands.Add("a.one", _ => { }));
        _editor.Commands.Add("a.ones", _ => { });
        Assert.Equal(["Warning: the command \"a.ones\" isn't in plugin.json, so it can't be run"], _recorder.Lines);
    }
}
