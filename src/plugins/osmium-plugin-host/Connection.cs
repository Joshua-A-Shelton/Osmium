using System.Buffers.Text;
using System.Collections.Concurrent;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace Osmium.PluginHost;

/// <summary>An answer that says the request failed, and why.</summary>
internal sealed class RequestFailedException(string message) : Exception(message);

/// <summary>
/// Messages to and from Osmium: JSON-RPC, each with a header that says how
/// long it is, as in the Language Server Protocol (spec §9.4). Writing can be
/// done from any thread, reading from one.
/// </summary>
internal sealed class Connection(Stream input, Stream output)
{
    private const int LongestHeader = 4096;

    private static readonly JsonSerializerOptions Compact = new()
    {
        // Text other than ASCII as it is: it's read by a JSON parser, never by a browser.
        Encoder = System.Text.Encodings.Web.JavaScriptEncoder.UnsafeRelaxedJsonEscaping,
    };

    private readonly BufferedStream _input = new(input);
    private readonly Lock _writing = new();
    private readonly ConcurrentDictionary<long, TaskCompletionSource<JsonNode?>> _requests = new();
    private long _lastRequest;

    /// <summary>The next message, or null at the end.</summary>
    /// <exception cref="InvalidDataException">It isn't one.</exception>
    public JsonObject? Read()
    {
        int length = -1;
        while (ReadHeaderLine() is { } line)
        {
            if (line.Length == 0)
            {
                if (length < 0)
                {
                    throw new InvalidDataException("a message doesn't say how long it is");
                }
                byte[] content = new byte[length];
                _input.ReadExactly(content);
                return JsonNode.Parse(content) as JsonObject
                    ?? throw new InvalidDataException("a message isn't an object");
            }
            ReadOnlySpan<byte> name = "Content-Length: "u8;
            if (line.AsSpan().StartsWith(name) &&
                (!Utf8Parser.TryParse(line.AsSpan(name.Length), out length, out _) || length < 0))
            {
                throw new InvalidDataException("a message's length isn't a number");
            }
        }
        return null;
    }

    public void Notify(string method, JsonObject parameters) =>
        Write(new JsonObject { ["jsonrpc"] = "2.0", ["method"] = method, ["params"] = parameters });

    public void Answer(JsonNode id, JsonNode? result) =>
        Write(new JsonObject { ["jsonrpc"] = "2.0", ["id"] = id.DeepClone(), ["result"] = result });

    public void AnswerError(JsonNode id, string message) => Write(new JsonObject
    {
        ["jsonrpc"] = "2.0",
        ["id"] = id.DeepClone(),
        ["error"] = new JsonObject { ["code"] = -32000, ["message"] = message },
    });

    /// <exception cref="RequestFailedException">Osmium says so.</exception>
    public Task<JsonNode?> Request(string method, JsonObject parameters)
    {
        long id = Interlocked.Increment(ref _lastRequest);
        // The answer comes on the reading thread, which must not run a plugin's code.
        TaskCompletionSource<JsonNode?> answer = new(TaskCreationOptions.RunContinuationsAsynchronously);
        _requests[id] = answer;
        Write(new JsonObject { ["jsonrpc"] = "2.0", ["id"] = id, ["method"] = method, ["params"] = parameters });
        return answer.Task;
    }

    /// <summary>Takes a message without a method: it's the answer to a request.</summary>
    public void Answered(JsonObject message)
    {
        if (message["id"] is JsonValue id && id.TryGetValue(out long number) &&
            _requests.TryRemove(number, out TaskCompletionSource<JsonNode?>? answer))
        {
            if (message["error"] is JsonObject error)
            {
                string reason = error["message"]?.ToString() ?? "Osmium gave no reason";
                answer.SetException(new RequestFailedException(reason));
            }
            else
            {
                answer.SetResult(message["result"]);
            }
        }
    }

    private byte[]? ReadHeaderLine()
    {
        List<byte> line = [];
        for (int next = _input.ReadByte(); next >= 0; next = _input.ReadByte())
        {
            if (next == '\n')
            {
                if (line.Count > 0 && line[^1] == '\r')
                {
                    line.RemoveAt(line.Count - 1);
                }
                return [.. line];
            }
            if (line.Count == LongestHeader)
            {
                throw new InvalidDataException("a message's header is too long");
            }
            line.Add((byte)next);
        }
        return null;
    }

    private void Write(JsonObject message)
    {
        byte[] content = JsonSerializer.SerializeToUtf8Bytes(message, Compact);
        byte[] header = Encoding.ASCII.GetBytes($"Content-Length: {content.Length}\r\n\r\n");
        lock (_writing)
        {
            try
            {
                output.Write(header);
                output.Write(content);
                output.Flush();
            }
            catch (IOException)
            {
                // Osmium is gone. The input ends too, which ends the host.
            }
        }
    }
}
