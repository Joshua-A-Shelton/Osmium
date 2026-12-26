using Osmium.Plugins;

namespace Hello;

public sealed class HelloPlugin : Plugin
{
    private int _greetings;

    public override void Start(Editor editor)
    {
        editor.Commands.Add("hello.greet", Greet);
        editor.Commands.Add("hello.fail", _ => throw new InvalidOperationException("this always fails"));
        editor.Commands.Add("hello.crash", Crash);
        editor.Commands.Add("hello.hang", _ => Thread.Sleep(TimeSpan.FromSeconds(15)));
        editor.Log.Info("started");
    }

    private async Task Greet(Editor editor)
    {
        ++_greetings;
        Console.WriteLine($"greeting number {_greetings}");
        await editor.Notify(_greetings == 1 ? "Hello!" : $"Hello again! ({_greetings})");
    }

    // On a thread of its own, where nothing handles it.
    private static async Task Crash(Editor editor)
    {
        new Thread(() => throw new InvalidOperationException("crashed on purpose")).Start();
        await Task.Delay(Timeout.Infinite);
    }
}
