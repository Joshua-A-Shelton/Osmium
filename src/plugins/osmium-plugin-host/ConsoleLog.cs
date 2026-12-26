using System.Text;
using Osmium.Plugins;

namespace Osmium.PluginHost;

/// <summary>
/// Takes what plugins write to the console, a line at a time, for Osmium's
/// log. The real output is for messages only.
/// </summary>
internal sealed class ConsoleLog(Connection connection, LogLevel level) : TextWriter
{
    private readonly Lock _lock = new();
    private readonly StringBuilder _line = new();

    public override Encoding Encoding => Encoding.UTF8;

    public override void Write(char value)
    {
        string? whole = null;
        lock (_lock)
        {
            if (value == '\n')
            {
                whole = _line.ToString().TrimEnd('\r');
                _line.Clear();
            }
            else
            {
                _line.Append(value);
            }
        }
        if (whole is not null)
        {
            RunningPlugin.WriteLog(connection, Turn.RunningPlugin, level, whole);
        }
    }
}
