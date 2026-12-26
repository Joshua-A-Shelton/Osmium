using System.Reflection;
using System.Runtime.Loader;
using Osmium.Plugins;

namespace Osmium.PluginHost;

/// <summary>
/// One plugin's assemblies, apart from other plugins', so that each can bring
/// its own version of a library, and be unloaded. They're read into memory:
/// the files stay free to be built again.
/// </summary>
internal sealed class PluginLoadContext(string plugin, string assemblyPath)
    : AssemblyLoadContext(plugin, isCollectible: true)
{
    // Not before it's used: it reads the plugin's folder.
    private readonly Lazy<AssemblyDependencyResolver> _resolver = new(() => new(assemblyPath));

    public Assembly LoadPlugin() => LoadCopy(assemblyPath);

    protected override Assembly? Load(AssemblyName assemblyName)
    {
        if (assemblyName.Name == typeof(Plugin).Assembly.GetName().Name)
        {
            return null; // the host's: a plugin may have a copy beside it, but there must be one
        }
        return _resolver.Value.ResolveAssemblyToPath(assemblyName) is { } path ? LoadCopy(path) : null;
    }

    protected override nint LoadUnmanagedDll(string unmanagedDllName) =>
        _resolver.Value.ResolveUnmanagedDllToPath(unmanagedDllName) is { } path ? LoadUnmanagedDllFromPath(path) : 0;

    private Assembly LoadCopy(string path)
    {
        using MemoryStream assembly = new(File.ReadAllBytes(path));
        string symbolsPath = Path.ChangeExtension(path, ".pdb"); // for line numbers in errors
        using MemoryStream? symbols = File.Exists(symbolsPath) ? new(File.ReadAllBytes(symbolsPath)) : null;
        return LoadFromStream(assembly, symbols);
    }
}
