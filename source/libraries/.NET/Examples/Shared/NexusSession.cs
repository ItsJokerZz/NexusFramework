using System.Net.Http;
using NexusFramework;

namespace NexusExamples;

public sealed class NexusSession : IAsyncDisposable
{
    private NexusSession(Library api) => Api = api;

    public Library Api { get; }

    public static async Task<NexusSession> OpenAsync(string ip)
    {
        if (string.IsNullOrWhiteSpace(ip))
            throw new UsageException("Give the console's IP address first: dotnet run -- <ip> <example>.");

        var api = new Library();

        if (!await api.IsRunning(ip))
            throw new UsageException($"NexusFramework is not answering at {ip}:2567. Send it with the 'payload' example.");

        await api.Connect(ip);
        return new NexusSession(api);
    }

    public async ValueTask DisposeAsync()
    {
        if (!Api.Target.Connected)
            return;

        try
        {
            await Api.Disconnect();
        }
        catch (Exception ex) when (ex is NexusFrameworkException or HttpRequestException)
        {
            Console.Error.WriteLine($"(disconnect: {ex.Message})");
        }
    }
}
