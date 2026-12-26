using System.Collections.Concurrent;
using System.Reflection;
using System.Text.Json.Nodes;
using Osmium.Plugins;

namespace Osmium.PluginHost;

/// <summary>
/// Does what Osmium asks (spec §9.4): starts plugins, runs their commands and
/// stops them. Its own thread reads the messages and never runs a plugin's
/// code, so it always answers a "ping".
/// </summary>
/// <remarks>
/// From Osmium: initialize { version }, plugin/start { plugin, assembly,
/// commands }, plugin/stop { plugin }, command/run { plugin, command }, ping.
/// All are requests.
/// To Osmium: notice/show { plugin, text, isError }, a request; and log
/// { plugin, level, text }, plugin/stuck { plugin }, plugin/responds
/// { plugin }, plugin/crashing { plugin }.
/// </remarks>
internal sealed class Host(Connection connection)
{
    /// <summary>Of the messages. Osmium only talks to a host with its own.</summary>
    public const int ProtocolVersion = 1;

    /// <summary>A part of a plugin's code that takes longer keeps the rest of it waiting too long.</summary>
    private static readonly TimeSpan StuckAfter = TimeSpan.FromSeconds(10);

    /// <summary>For plugins' Stop, when Osmium ends.</summary>
    private static readonly TimeSpan LongestStop = TimeSpan.FromSeconds(1);

    private readonly ConcurrentDictionary<string, RunningPlugin> _plugins = new();

    /// <summary>Returns when Osmium has ended, with the program's exit code.</summary>
    public int Run()
    {
        using Timer check = new(_ => LookForStuck(), null, TimeSpan.FromSeconds(1), TimeSpan.FromSeconds(1));
        while (connection.Read() is { } message)
        {
            if (message["method"] is null)
            {
                connection.Answered(message);
            }
            else if (message["id"] is { } id)
            {
                _ = Handle(id, message["method"]!.ToString(), message["params"] as JsonObject ?? []);
            }
        }
        Task[] stops = [.. _plugins.Values.Select(plugin => plugin.Stop())];
        try
        {
            Task.WaitAll(stops, LongestStop);
        }
        catch (AggregateException)
        {
            // There's no one left to tell.
        }
        return 0;
    }

    private async Task Handle(JsonNode id, string method, JsonObject parameters)
    {
        string name = parameters["plugin"]?.ToString() ?? "";
        try
        {
            // Up to the first await this is the reading thread, so requests
            // reach each plugin in the order they came.
            switch (method)
            {
                case "initialize":
                    connection.Answer(id, new JsonObject { ["version"] = ProtocolVersion });
                    return;
                case "ping":
                    break;
                case "plugin/start":
                    await Start(name, parameters);
                    break;
                case "plugin/stop":
                    if (_plugins.TryRemove(name, out RunningPlugin? stopped))
                    {
                        await stopped.Stop();
                    }
                    break;
                case "command/run":
                    RunningPlugin plugin = _plugins.GetValueOrDefault(name)
                        ?? throw new PluginException("the plugin isn't running.");
                    await plugin.RunCommand(parameters["command"]?.ToString() ?? "");
                    break;
                default:
                    connection.AnswerError(id, $"unknown request: {method}");
                    return;
            }
            connection.Answer(id, null);
        }
        catch (Exception thrown)
        {
            // What a constructor throws comes in another one.
            Exception exception = thrown is TargetInvocationException { InnerException: { } inner } ? inner : thrown;
            if (exception is not PluginException)
            {
                RunningPlugin.WriteLog(connection, name, LogLevel.Error, exception.ToString());
            }
            connection.AnswerError(id, exception.Message);
        }
    }

    private async Task Start(string name, JsonObject parameters)
    {
        HashSet<string> commands = [.. (parameters["commands"] as JsonArray ?? []).Select(command => $"{command}")];
        RunningPlugin plugin = new(name, parameters["assembly"]?.ToString() ?? "", commands, connection);
        if (!_plugins.TryAdd(name, plugin))
        {
            throw new PluginException("the plugin is running already.");
        }
        try
        {
            await plugin.Start();
        }
        catch
        {
            _plugins.TryRemove(name, out _);
            throw;
        }
    }

    private void LookForStuck()
    {
        foreach (RunningPlugin plugin in _plugins.Values)
        {
            bool isStuck = plugin.Turn.Busy > StuckAfter;
            if (isStuck != plugin.IsStuck)
            {
                plugin.IsStuck = isStuck;
                string method = isStuck ? "plugin/stuck" : "plugin/responds";
                connection.Notify(method, new JsonObject { ["plugin"] = plugin.Name });
            }
        }
    }

    /// <summary>The process is about to end: says whose fault it was, if that can be told.</summary>
    public void Crashing(object error)
    {
        string? plugin = Turn.RunningPlugin ?? PluginIn(error as Exception);
        RunningPlugin.WriteLog(connection, plugin, LogLevel.Error, $"unhandled: {error}");
        connection.Notify("plugin/crashing", new JsonObject { ["plugin"] = plugin });
    }

    /// <summary>On a thread of the plugin's own, the methods it came through tell.</summary>
    private static string? PluginIn(Exception? exception)
    {
        if (exception is null)
        {
            return null;
        }
        foreach (System.Diagnostics.StackFrame frame in new System.Diagnostics.StackTrace(exception).GetFrames())
        {
            if (frame.GetMethod()?.Module.Assembly is { } assembly &&
                System.Runtime.Loader.AssemblyLoadContext.GetLoadContext(assembly) is PluginLoadContext context)
            {
                return context.Name;
            }
        }
        return PluginIn(exception.InnerException);
    }
}
