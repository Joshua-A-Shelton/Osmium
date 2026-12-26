namespace Osmium.Plugins;

internal enum LogLevel
{
    Info,
    Warning,
    Error,
}

/// <summary>What the plugin host does for one plugin's <see cref="Editor"/>.</summary>
internal interface IEditorConnection
{
    Task Notify(string text, bool isError);

    void Log(LogLevel level, string text);
}
