using NexusFramework;

namespace NexusExamples;

public static class DiscoveryExample
{
    public static async Task Run(ExampleArgs args)
    {
        var consoles = await Library.DiscoverConsoles(waitMs: 1500, checkNexus: true);

        foreach (var c in consoles)
            Console.WriteLine($"{c.Type} '{c.Name}' at {c.IP}, firmware {c.SystemVersion}" +
                              (c.Standby ? ", in rest mode" : "") +
                              (c.NexusRunning ? $", NexusFramework {c.PayloadVersion} (build {c.PayloadBuild}), running {c.RunningApp}" : ""));

        if (consoles.Count == 0)
            Console.WriteLine("No console answered the discovery broadcast (rest mode with network off, or a network that blocks broadcasts).");

        if (args.Flag("sweep"))
        {
            Console.WriteLine("Sweeping the local subnets for port 2567...");
            foreach (string ip in await Library.SweepForNexus(timeoutMs: 400))
            {
                var console = await Library.GetConsole(ip);
                Console.WriteLine($"  NexusFramework answers at {ip}" + (console is null ? "" : $": {console.Name}, firmware {console.Firmware}"));
            }
        }
    }
}
