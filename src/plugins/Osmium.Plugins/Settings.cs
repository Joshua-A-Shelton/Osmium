namespace Osmium.Plugins;

/// <summary>
/// A plugin's settings: which there are, and their defaults, is in its
/// plugin.json. The user changes them in settings.json.
/// </summary>
public sealed class Settings
{
    // By name: string, bool, double or string[]. Replaced as a whole, so that
    // it can be read from any thread.
    private volatile IReadOnlyDictionary<string, object> _values;

    internal Settings(IReadOnlyDictionary<string, object> values) => _values = values;

    /// <summary>
    /// Some settings have other values now: these, by their names. It's called
    /// like the plugin's commands, one part of its code at a time.
    /// </summary>
    public event Action<IReadOnlyList<string>>? Changed;

    /// <summary>What a setting is now, without waiting.</summary>
    /// <typeparam name="T">
    /// <c>string</c>, <c>bool</c>, <c>double</c>, <c>int</c> (then the number is
    /// rounded) or <c>IReadOnlyList&lt;string&gt;</c>.
    /// </typeparam>
    /// <exception cref="ArgumentException">It isn't in plugin.json, or is of another type.</exception>
    public T Get<T>(string name)
    {
        if (!_values.TryGetValue(name, out object? value))
        {
            throw new ArgumentException($"the setting \"{name}\" isn't in plugin.json");
        }
        if (typeof(T) == typeof(int) && value is double number)
        {
            value = (int)Math.Round(number);
        }
        return value is T wanted
            ? wanted
            : throw new ArgumentException($"the setting \"{name}\" isn't a {typeof(T).Name}");
    }

    /// <summary>What's no longer there stays as it was: the code that runs may be older than plugin.json.</summary>
    internal void Update(IReadOnlyDictionary<string, object> values)
    {
        IReadOnlyDictionary<string, object> before = _values;
        string[] changed =
            [.. values.Where(item => !before.TryGetValue(item.Key, out object? old) || !IsSame(old, item.Value))
                .Select(item => item.Key)];
        if (changed.Length == 0)
        {
            return;
        }
        Dictionary<string, object> all = new(before);
        foreach (string name in changed)
        {
            all[name] = values[name];
        }
        _values = all;
        Changed?.Invoke(changed);
    }

    private static bool IsSame(object one, object other) =>
        one is string[] list && other is string[] otherList ? list.SequenceEqual(otherList) : one.Equals(other);
}
