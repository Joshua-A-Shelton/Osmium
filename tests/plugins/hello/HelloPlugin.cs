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
        editor.Commands.Add("hello.wait", async _ =>
        {
            try
            {
                await Task.Delay(Timeout.Infinite, editor.Stopping);
            }
            finally
            {
                editor.Log.Info("no longer waiting");
            }
        });
        editor.Commands.Add("hello.wave", _ => Task.Delay(1)); // not in plugin.json
        editor.Settings.Changed += names =>
        {
            editor.Log.Info($"changed: {string.Join(", ", names)}");
            if (editor.Settings.Get<string>("hello.greeting") == "")
            {
                throw new InvalidOperationException("there's nothing to say");
            }
        };
        editor.Log.Info("started");
    }

    private async Task Greet(Editor editor)
    {
        ++_greetings;
        Console.WriteLine($"greeting number {_greetings}");
        await editor.Notify(_greetings == 1
            ? editor.Settings.Get<string>("hello.greeting")
            : $"Hello again! ({_greetings})");
    }

    // On a thread of its own, where nothing handles it.
    private static async Task Crash(Editor editor)
    {
        new Thread(() => throw new InvalidOperationException("crashed on purpose")).Start();
        await Task.Delay(Timeout.Infinite);
    }
}
