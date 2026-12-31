using NexusFramework;

namespace NexusExamples;

public static class ConnectExample
{
    public static async Task Run(ExampleArgs args)
    {
        var api = new Library();
        Console.WriteLine($"Library v{api.LibraryVersion.Version:F2} build {api.LibraryVersion.BuildNumber}");

        if (!await api.IsRunning(args.Ip))
        {
            Console.WriteLine($"NexusFramework is not running on {args.Ip}. Try: dotnet run -- {args.Ip} payload");
            return;
        }

        await api.Connect(args.Ip);

        try
        {
            Console.WriteLine($"Payload v{api.APIVersion.Version:F2} build {api.APIVersion.BuildNumber} ({api.APIVersion.BuildDate})");

            await api.GetTargetInfo();
            var t = api.Target;

            Console.WriteLine($"{t.ConsoleType} '{t.Name}' ({t.Model}), firmware {t.Firmware:F2}, user {t.Username}");
            Console.WriteLine($"CPU {t.CPUTemp}°C, SoC {t.SoCTemp}°C, {t.CPUFrequency} MHz, up {t.Uptime}");
            Console.WriteLine($"Storage: {t.Storage.Used} of {t.Storage.Total} used ({t.Storage.PercentageUsed}), {t.Storage.Free} free");

            var net = await api.GetNetworkInfo();
            Console.WriteLine($"Network: {(net.Wireless ? $"Wi-Fi '{net.SSID}' {net.SignalPercent}%" : "wired")}, {net.IP}, MAC {net.MAC}");
        }
        finally
        {
            await api.Disconnect(unload: false, clearTarget: false);
        }

        Console.WriteLine($"Disconnected from {api.Target.IP}.");
    }
}
