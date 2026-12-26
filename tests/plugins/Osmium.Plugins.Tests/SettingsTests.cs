using Xunit;

namespace Osmium.Plugins.Tests;

public sealed class SettingsTests
{
    private readonly Settings _settings = new(new Dictionary<string, object>
    {
        ["a.text"] = "one",
        ["a.number"] = 2.6,
        ["a.isOn"] = true,
        ["a.list"] = new[] { "x", "y" },
    });

    [Fact]
    public void HasEachType()
    {
        Assert.Equal("one", _settings.Get<string>("a.text"));
        Assert.Equal(2.6, _settings.Get<double>("a.number"));
        Assert.Equal(3, _settings.Get<int>("a.number"));
        Assert.True(_settings.Get<bool>("a.isOn"));
        Assert.Equal(["x", "y"], _settings.Get<IReadOnlyList<string>>("a.list"));
        Assert.Throws<ArgumentException>(() => _settings.Get<string>("a.nothing"));
        Assert.Throws<ArgumentException>(() => _settings.Get<string>("a.isOn"));
    }

    [Fact]
    public void TellsOnlyWhatChanged()
    {
        List<string> told = [];
        _settings.Changed += told.AddRange;
        _settings.Update(new Dictionary<string, object> { ["a.text"] = "one", ["a.list"] = new[] { "x", "y" } });
        Assert.Empty(told);
        _settings.Update(new Dictionary<string, object> { ["a.text"] = "two", ["a.new"] = 1.0 });
        Assert.Equal(["a.text", "a.new"], told);
        Assert.Equal("two", _settings.Get<string>("a.text"));
        Assert.True(_settings.Get<bool>("a.isOn")); // still there
    }
}
