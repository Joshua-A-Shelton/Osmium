namespace Osmium.Plugins;

/// <summary>Osmium, as a plugin sees it.</summary>
public sealed class Editor
{
    private readonly IEditorConnection _connection;

    internal Editor(IEditorConnection connection, IReadOnlySet<string> commandNames)
    {
        _connection = connection;
        Log = new Log(connection);
        Commands = new Commands(commandNames, Log);
    }

    /// <summary>What the plugin's commands do.</summary>
    public Commands Commands { get; }

    /// <summary>Osmium's log. What's written to the console goes there too.</summary>
    public Log Log { get; }

    /// <summary>Shows a notification. It begins with the plugin's name.</summary>
    /// <returns>Done once Osmium has it, not when it's gone again.</returns>
    public Task Notify(string text) => _connection.Notify(text, isError: false);

    /// <summary>The same for something that went wrong.</summary>
    public Task NotifyError(string text) => _connection.Notify(text, isError: true);
}
