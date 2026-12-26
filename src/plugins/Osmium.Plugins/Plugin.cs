namespace Osmium.Plugins;

/// <summary>
/// A plugin: its assembly has one class derived from this. What it adds to
/// Osmium is in its plugin.json; the class says what that does.
/// </summary>
/// <remarks>
/// A plugin's code runs one part at a time, so it needs no locks. While one
/// part waits with <c>await</c>, another may run. Work that keeps a processor
/// busy belongs in <see cref="Task.Run(Action)"/>, or the plugin's other parts
/// wait for it.
/// </remarks>
public abstract class Plugin
{
    /// <summary>Called once, when the plugin is first needed.</summary>
    public abstract void Start(Editor editor);

    /// <summary>Called when the plugin is turned off or loaded anew, and when Osmium ends. It has a second then.</summary>
    public virtual void Stop()
    {
    }
}
