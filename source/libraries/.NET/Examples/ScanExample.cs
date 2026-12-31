using NexusFramework;
using static NexusFramework.Definitions;

namespace NexusExamples;

public static class ScanExample
{
    public static async Task Run(ExampleArgs args)
    {
        await using var session = await NexusSession.OpenAsync(args.Ip);
        var api = session.Api;

        string? spec = args.Arg(0);
        string? valueText = args.Arg(1);
        if (valueText is null && spec is not null && int.TryParse(spec, out _) && (await Targets.FindAsync(api, spec)) is null)
            (spec, valueText) = (null, spec);

        var target = await Targets.ReadOnlyAsync(api, spec);
        Console.WriteLine($"Target: {target}");

        await AobAndReferences(api, target.Target, args.Option("pattern") ?? "55 48 89 E5");

        if (valueText is not null)
        {
            if (!int.TryParse(valueText, out int value))
                throw new UsageException($"'{valueText}' is not an int.");

            await ValueScan(api, target.Target, value, args.Token);
        }
    }

    private static async Task AobAndReferences(Library api, ProcessTarget process, string pattern)
    {
        var exe = await api.GetBaseAddress(process);
        var aob = await api.AobScan(pattern, new ScanRange { Module = exe.Module }, maxResults: 5, process: process);

        Console.WriteLine($"AOB '{pattern}' in {exe.Module}: {aob.Addresses.Length}{(aob.Truncated ? "+" : "")} hits, " +
                          $"{aob.BytesScanned / 1048576:N0} MB in {aob.Regions} regions, {aob.TimeMs} ms");

        foreach (ulong hit in aob.Addresses)
            Console.WriteLine($"  0x{hit:X} (+0x{hit - exe.Base:X})");

        if (aob.Addresses.Length == 0)
            return;

        ulong first = aob.Addresses[0];
        var refs = await api.FindReferences(first, includePointers: true, max: 20, process: process);

        Console.WriteLine($"References to 0x{first:X}: {refs.Count}");
        foreach (var r in refs)
            Console.WriteLine($"  0x{r.Address:X} {r.Kind,-7} {Convert.ToHexString(r.Bytes)}");
    }

    private static async Task ValueScan(Library api, ProcessTarget process, int value, CancellationToken token)
    {
        ScanStatus status;
        try
        {
            status = await api.FirstScan(value, ScanCompare.Exact, process: process);
        }
        catch (NexusApiException ex) when (ex.Code == ApiErrorCode.TargetBusy)
        {
            Console.WriteLine("Another scan is running on the console; try again when it is done.");
            return;
        }

        Console.WriteLine($"First scan for {value}: {status.Count:N0} candidates in {status.TimeMs} ms");

        try
        {
            while (status.Count > 0 && !token.IsCancellationRequested)
            {
                await PrintResults(api, status);

                Console.Write("Change it in the game, then type the new value (Enter = unchanged, q = stop): ");
                string? line = Console.ReadLine()?.Trim();

                if (line is null || line.Equals("q", StringComparison.OrdinalIgnoreCase))
                    break;

                status = line.Length == 0
                    ? await api.NextScan(ScanCompare.Unchanged)
                    : int.TryParse(line, out int next)
                        ? await api.NextScan(ScanCompare.Exact, next)
                        : throw new UsageException($"'{line}' is not an int.");

                Console.WriteLine($"Pass {status.Passes}: {status.Count:N0} left");
            }
        }
        finally
        {
            await api.ClearScan();
        }
    }

    private static async Task PrintResults(Library api, ScanStatus status)
    {
        if (status.Count > 10)
            return;

        foreach (var r in await api.GetScanResults(0, 10, live: true))
            Console.WriteLine($"  0x{r.Address:X} = {r.Value}");
    }
}
