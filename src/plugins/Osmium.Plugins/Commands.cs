namespace Osmium.Plugins;

/// <summary>
/// What a plugin's commands do. Which there are, with their titles and keys,
/// is in its plugin.json.
/// </summary>
public sealed class Commands
{
    private readonly IReadOnlySet<string> _known;
    private readonly Log _log;
    private readonly Dictionary<string, Func<Editor, Task>> _added = [];

    internal Commands(IReadOnlySet<string> known, Log log)
    {
        _known = known;
        _log = log;
    }

    /// <summary>Says what a command does. An exception it doesn't handle is shown to the user.</summary>
    /// <exception cref="ArgumentException">It was said before.</exception>
    public void Add(string name, Func<Editor, Task> run)
    {
        ArgumentNullException.ThrowIfNull(run);
        _added.Add(name, run);
        if (!_known.Contains(name))
        {
            _log.Warning($"the command \"{name}\" isn't in plugin.json, so it can't be run");
        }
    }

    /// <summary>The same for a method without <c>await</c>.</summary>
    /// <exception cref="ArgumentException">It was said before.</exception>
    public void Add(string name, Action<Editor> run)
    {
        ArgumentNullException.ThrowIfNull(run);
        Add(name, editor =>
        {
            run(editor);
            return Task.CompletedTask;
        });
    }

    internal Func<Editor, Task>? Find(string name) => _added.GetValueOrDefault(name);
}
