using NexusFramework;

namespace NexusExamples;

public static class PayloadExample
{
    public static async Task Run(ExampleArgs args)
    {
        string? path = args.Arg(0);
        var api = new Library();

        if (path is not null && !File.Exists(path))
            throw new UsageException($"Payload file not found: {path}");

        if (path is null && await api.IsRunning(args.Ip))
        {
            Console.WriteLine($"NexusFramework is already running on {args.Ip}.");
            return;
        }

        try
        {
            await api.SendPayload(args.Ip, path);
        }
        catch (PayloadLoaderNotFoundException ex)
        {
            Console.WriteLine($"No payload loader on {ex.Host}: start one on the console and try again.");
            Console.WriteLine(ex.Message);
            return;
        }

        if (path is not null)
        {
            Console.WriteLine($"Sent {Path.GetFileName(path)}.");
            return;
        }

        for (int attempt = 1; attempt <= 20; attempt++)
        {
            await Task.Delay(500, args.Token);

            if (await api.IsRunning(args.Ip))
            {
                Console.WriteLine($"NexusFramework is running on {args.Ip} (after {attempt * 0.5:F1}s).");
                return;
            }
        }

        Console.WriteLine("Sent, but the payload did not answer within 10s. Check the console's notifications.");
    }
}
