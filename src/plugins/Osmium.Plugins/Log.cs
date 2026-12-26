namespace Osmium.Plugins;

/// <summary>Osmium's log, where each line begins with the plugin's name. From any thread.</summary>
public sealed class Log
{
    private readonly IEditorConnection _connection;

    internal Log(IEditorConnection connection) => _connection = connection;

    /// <summary>Something that's good to know.</summary>
    public void Info(string text) => _connection.Log(LogLevel.Info, text);

    /// <summary>Something isn't as it should be.</summary>
    public void Warning(string text) => _connection.Log(LogLevel.Warning, text);

    /// <summary>Something failed.</summary>
    public void Error(string text) => _connection.Log(LogLevel.Error, text);
}
