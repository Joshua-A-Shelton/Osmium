using Osmium.PluginHost;
using Xunit;

namespace Osmium.Plugins.Tests;

public sealed class TurnTests
{
    [Fact]
    public async Task RunsOnePartAtATime()
    {
        Turn turn = new("a");
        int count = 0; // without a lock: that's the point
        int running = 0;
        bool overlapped = false;
        async Task Part()
        {
            for (int i = 0; i < 200; ++i)
            {
                overlapped |= Interlocked.Increment(ref running) > 1;
                ++count;
                Interlocked.Decrement(ref running);
                await Task.Yield();
            }
        }
        await Task.WhenAll(Enumerable.Range(0, 20).Select(_ => turn.Run(Part)));
        Assert.Equal(4000, count);
        Assert.False(overlapped);
    }

    [Fact]
    public async Task AnotherPartRunsWhileOneWaits()
    {
        Turn turn = new("a");
        TaskCompletionSource gate = new();
        Task waiting = turn.Run(() => gate.Task);
        await turn.Run(() =>
        {
            gate.SetResult();
            return Task.CompletedTask;
        });
        await waiting;
    }

    [Fact]
    public async Task KeepsTheOrder()
    {
        Turn turn = new("a");
        List<int> order = [];
        await Task.WhenAll(Enumerable.Range(0, 100).Select(i => turn.Run(() =>
        {
            order.Add(i);
            return Task.CompletedTask;
        })));
        Assert.Equal(Enumerable.Range(0, 100), order);
    }

    [Fact]
    public async Task PassesExceptionsOn()
    {
        Turn turn = new("a");
        await Assert.ThrowsAsync<FormatException>(() => turn.Run(() => throw new FormatException()));
        await Assert.ThrowsAsync<FormatException>(() => turn.Run(async () =>
        {
            await Task.Yield();
            throw new FormatException();
        }));
        await turn.Run(() => Task.CompletedTask); // and goes on
    }

    [Fact]
    public async Task KnowsWhoseCodeRuns()
    {
        Turn turn = new("a");
        List<string?> names = [Turn.RunningPlugin];
        await turn.Run(async () =>
        {
            names.Add(Turn.RunningPlugin);
            names.Add(await Task.Run(() => Turn.RunningPlugin)); // on another thread
            names.Add(Turn.RunningPlugin);
        });
        names.Add(Turn.RunningPlugin);
        Assert.Equal([null, "a", "a", "a", null], names);
    }

    [Fact]
    public async Task SaysHowLongAPartTakes()
    {
        Turn turn = new("a");
        using ManualResetEventSlim gate = new();
        Assert.Equal(TimeSpan.Zero, turn.Busy);
        Task blocked = turn.Run(() =>
        {
            gate.Wait();
            return Task.CompletedTask;
        });
        while (turn.Busy < TimeSpan.FromMilliseconds(20))
        {
            await Task.Delay(1, TestContext.Current.CancellationToken);
        }
        gate.Set();
        await blocked;
        await turn.Run(() => Task.Delay(1)); // waiting isn't being busy
    }
}
