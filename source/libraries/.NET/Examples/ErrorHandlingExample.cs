using System.Net.Http;
using NexusFramework;
using static NexusFramework.Definitions;

namespace NexusExamples;

public static class ErrorHandlingExample
{
    private const int NoSuchPid = 999_999;

    public static async Task Run(ExampleArgs args)
    {
        var fresh = new Library();
        try
        {
            await fresh.GetSystemStats();
        }
        catch (TargetNotConnectedException ex)
        {
            Console.WriteLine($"1. {ex.GetType().Name}: {ex.Message}");
        }

        await using var session = await NexusSession.OpenAsync(args.Ip);
        var api = session.Api;

        try
        {
            await api.GetProcessDetails(ProcessTarget.Pid(NoSuchPid));
        }
        catch (NexusApiException ex)
        {
            Console.WriteLine($"2. '{ex.Command}' -> {ex.Code}: {ex.Detail}");
            Console.WriteLine($"   {Describe(ex)}");
        }

        try
        {
            await api.RemoteCallMethod(ProcessTarget.Pid(NoSuchPid), 0x1000, false, 1, 2, 3, 4, 5, 6, 7);
        }
        catch (ArgumentException ex)
        {
            Console.WriteLine($"3. {ex.GetType().Name}: {ex.Message}");
        }

        try
        {
            var stats = await api.GetSystemStats().WaitAsync(TimeSpan.FromSeconds(5), args.Token);
            Console.WriteLine($"4. Stats within 5s: CPU {stats.CpuTemp}°C");
        }
        catch (TimeoutException)
        {
            Console.WriteLine("4. No answer within 5s (client-side deadline).");
        }
        catch (NexusTimeoutException ex)
        {
            Console.WriteLine($"4. '{ex.Command}' timed out after {ex.Timeout.TotalSeconds:F0}s.");
        }

        var users = await WithReconnectAsync(api, args.Ip, () => api.GetUsers(), args.Token);
        Console.WriteLine($"5. {users.Count} user(s) signed in");
    }

    public static string Describe(NexusApiException ex) => ex.Code switch
    {
        ApiErrorCode.NotConnected     => "Connect again. (The library already re-claims the payload once on its own.)",
        ApiErrorCode.InvalidArguments => "A parameter was wrong or missing; Detail says which.",
        ApiErrorCode.NoOpenApp        => "No game is running and no process was named: pass a ProcessTarget.",
        ApiErrorCode.NotFound         => "The process, module, symbol, file or import named does not exist.",
        ApiErrorCode.PS4Only or ApiErrorCode.PS5Only => "Not available on this console.",
        ApiErrorCode.TargetBusy       => "Another request holds the process (or a scan runs). The library already retried; try later.",
        ApiErrorCode.NotAttached      => "Attach the debugger first.",
        ApiErrorCode.NotStopped       => "Stop the process first (StopProcess, or a Break breakpoint).",
        ApiErrorCode.LimitReached     => "Out of slots (e.g. the four hardware watchpoints).",
        ApiErrorCode.OperationFailed  => "The console refused or the code crashed; Detail has the step and errno.",
        _                             => "Unexpected; Detail may say more.",
    };

    public static async Task<T> WithReconnectAsync<T>(Library api, string ip, Func<Task<T>> command, CancellationToken token)
    {
        try
        {
            return await command();
        }
        catch (Exception ex) when (ex is HttpRequestException or NexusTimeoutException)
        {
            Console.WriteLine($"   lost the console ({ex.Message}); waiting for it...");
        }

        for (int attempt = 1; !await api.IsRunning(ip); attempt++)
        {
            if (attempt == 10)
                throw new NexusFrameworkException($"The payload at {ip} did not come back.");

            await Task.Delay(TimeSpan.FromSeconds(Math.Min(10, attempt * 2)), token);
        }

        await api.Connect(ip);
        return await command();
    }
}
