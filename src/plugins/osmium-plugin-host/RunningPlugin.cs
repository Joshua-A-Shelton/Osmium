using System.Reflection;
using System.Text.Json.Nodes;
using Osmium.Plugins;

namespace Osmium.PluginHost;

/// <summary>A plugin that has been started: its code, and its way to Osmium.</summary>
internal sealed class RunningPlugin : IEditorConnection
{
    private readonly Connection _connection;
    private readonly PluginLoadContext _context;
    private readonly string _assemblyPath;
    private readonly Editor _editor;
    private Plugin? _plugin;

    /// <param name="name">Its folder's, which is what it's known by.</param>
    /// <param name="assemblyPath">Of the file with its code.</param>
    /// <param name="commands">Those in its plugin.json.</param>
    public RunningPlugin(string name, string assemblyPath, IReadOnlySet<string> commands, Connection connection)
    {
        Name = name;
        Turn = new Turn(name);
        _assemblyPath = assemblyPath;
        _connection = connection;
        _context = new PluginLoadContext(name, assemblyPath);
        _editor = new Editor(this, commands);
    }

    public string Name { get; }

    public Turn Turn { get; }

    /// <summary>Whether Osmium was told that it doesn't respond.</summary>
    public bool IsStuck { get; set; }

    public Task Start() => Turn.Run(() =>
    {
        if (!File.Exists(_assemblyPath))
        {
            throw new PluginException($"{Path.GetFileName(_assemblyPath)} wasn't found.");
        }
        Type[] types = [.. FindTypes(_context.LoadPlugin())];
        if (types.Length != 1)
        {
            string file = Path.GetFileName(_assemblyPath);
            throw new PluginException(types.Length == 0
                ? $"{file} has no class derived from Plugin."
                : $"{file} has more than one class derived from Plugin.");
        }
        _plugin = (Plugin)Activator.CreateInstance(types[0])!;
        _plugin.Start(_editor);
        return Task.CompletedTask;
    });

    public Task RunCommand(string command) => Turn.Run(() =>
    {
        Func<Editor, Task> run = _editor.Commands.Find(command)
            ?? throw new PluginException("the plugin doesn't say what this command does.");
        return run(_editor);
    });

    public async Task Stop()
    {
        try
        {
            await Turn.Run(() =>
            {
                _plugin?.Stop();
                return Task.CompletedTask;
            });
        }
        finally
        {
            _plugin = null;
            _context.Unload();
        }
    }

    public Task Notify(string text, bool isError) => _connection.Request("notice/show", new JsonObject
    {
        ["plugin"] = Name,
        ["text"] = text,
        ["isError"] = isError,
    });

    public void Log(LogLevel level, string text) => WriteLog(_connection, Name, level, text);

    /// <param name="plugin">Whose it is, or null for the host's own.</param>
    public static void WriteLog(Connection connection, string? plugin, LogLevel level, string text) =>
        connection.Notify("log", new JsonObject { ["plugin"] = plugin, ["level"] = (int)level, ["text"] = text });

    private static IEnumerable<Type> FindTypes(Assembly assembly) =>
        assembly.GetTypes().Where(type => type.IsSubclassOf(typeof(Plugin)) && !type.IsAbstract);
}

/// <summary>Something is wrong with a plugin itself. The message is for its author, and needs no stack trace.</summary>
internal sealed class PluginException(string message) : Exception(message);
