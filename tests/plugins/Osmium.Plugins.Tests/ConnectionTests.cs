using System.Text;
using System.Text.Json.Nodes;
using Osmium.PluginHost;
using Xunit;

namespace Osmium.Plugins.Tests;

public sealed class ConnectionTests
{
    private static Connection Reading(string text) =>
        new(new MemoryStream(Encoding.UTF8.GetBytes(text)), new MemoryStream());

    [Fact]
    public void ReadsMessagesUntilTheEnd()
    {
        Connection connection = Reading(
            "Content-Length: 7\r\n\r\n{\"a\":1}Content-Type: x\r\nContent-Length: 10\r\n\r\n{\"b\":\"ä\"}");
        Assert.Equal(1, (int)connection.Read()!["a"]!);
        Assert.Equal("ä", (string)connection.Read()!["b"]!);
        Assert.Null(connection.Read());
    }

    [Theory]
    [InlineData("\r\n{}")]
    [InlineData("Content-Length: many\r\n\r\n{}")]
    [InlineData("Content-Length: -2\r\n\r\n{}")]
    [InlineData("Content-Length: 2\r\n\r\n[]")]
    public void RefusesWhatIsNoMessage(string text) => Assert.Throws<InvalidDataException>(() => Reading(text).Read());

    [Fact]
    public async Task GivesAnswersToTheirRequests()
    {
        MemoryStream output = new();
        Connection connection = new(new MemoryStream(), output);
        Task<JsonNode?> first = connection.Request("a", []);
        Task<JsonNode?> second = connection.Request("b", []);
        foreach (string answer in (string[])[
            """{"id":2,"error":{"message":"no"}}""",
            """{"id":1,"result":5}""",
            """{"id":1,"result":6}""", // once is enough
        ])
        {
            connection.Answered((JsonObject)JsonNode.Parse(answer)!);
        }
        Assert.Equal(5, (int)(await first)!);
        Assert.Equal("no", (await Assert.ThrowsAsync<RequestFailedException>(() => second)).Message);

        output.Position = 0;
        Connection other = new(output, new MemoryStream());
        Assert.Equal("a", (string)other.Read()!["method"]!);
        Assert.Equal("b", (string)other.Read()!["method"]!);
    }
}
