// Runs Osmium's plugins, in a process of their own (spec §9.2), so that one
// that crashes doesn't take the editor with it. Its input ends when Osmium
// does, and then so does this.

using Osmium.PluginHost;
using Osmium.Plugins;

using Stream input = Console.OpenStandardInput();
using Stream output = Console.OpenStandardOutput();
Connection connection = new(input, output);
Host host = new(connection);
Console.SetOut(new ConsoleLog(connection, LogLevel.Info));
Console.SetError(new ConsoleLog(connection, LogLevel.Error));
AppDomain.CurrentDomain.UnhandledException += (_, args) => host.Crashing(args.ExceptionObject);
return host.Run();
