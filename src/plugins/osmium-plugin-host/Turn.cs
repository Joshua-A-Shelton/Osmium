using System.Collections.Concurrent;
using System.Diagnostics;

namespace Osmium.PluginHost;

/// <summary>
/// Runs one plugin's code, one part at a time, on the thread pool's threads
/// (spec §9.5). What follows an <c>await</c> comes back here by itself, as
/// this is the code's synchronization context.
/// </summary>
internal sealed class Turn(string plugin) : SynchronizationContext
{
    private static readonly AsyncLocal<string?> Running = new(); // goes along to threads that code starts

    private readonly ConcurrentQueue<(SendOrPostCallback Run, object? State)> _parts = new();
    private int _count;      // of parts that wait or run
    private long _partBegan; // when the one that runs did; 0 for none

    /// <summary>The plugin whose code runs here, or null. Also in what it does on other threads.</summary>
    public static string? RunningPlugin => Running.Value;

    /// <summary>How long the part that runs has been at it.</summary>
    public TimeSpan Busy => Interlocked.Read(ref _partBegan) is not 0 and long began
        ? Stopwatch.GetElapsedTime(began)
        : TimeSpan.Zero;

    /// <summary>Runs this when it's its turn. The task has its result, or its exception.</summary>
    public Task Run(Func<Task> work)
    {
        TaskCompletionSource done = new(TaskCreationOptions.RunContinuationsAsynchronously);
        Post(async _ =>
        {
            try
            {
                await work();
                done.SetResult();
            }
            catch (Exception exception)
            {
                done.SetException(exception);
            }
        }, null);
        return done.Task;
    }

    public override void Post(SendOrPostCallback d, object? state)
    {
        _parts.Enqueue((d, state));
        if (Interlocked.Increment(ref _count) == 1)
        {
            ThreadPool.UnsafeQueueUserWorkItem(static turn => turn.RunParts(), this, preferLocal: false);
        }
    }

    public override void Send(SendOrPostCallback d, object? state)
    {
        if (Current == this)
        {
            d(state);
            return;
        }
        using ManualResetEventSlim done = new();
        Post(_ =>
        {
            try
            {
                d(state);
            }
            finally
            {
                done.Set();
            }
        }, null);
        done.Wait();
    }

    public override SynchronizationContext CreateCopy() => this;

    private void RunParts()
    {
        SynchronizationContext? before = Current;
        SetSynchronizationContext(this);
        Running.Value = plugin;
        do
        {
            _parts.TryDequeue(out (SendOrPostCallback Run, object? State) part);
            Interlocked.Exchange(ref _partBegan, Stopwatch.GetTimestamp());
            // Without a catch: what no one handles ends the process, as in any
            // other program, and says which plugin it was (Host).
            part.Run(part.State);
            Interlocked.Exchange(ref _partBegan, 0);
        } while (Interlocked.Decrement(ref _count) > 0);
        Running.Value = null;
        SetSynchronizationContext(before);
    }
}
