using System.Net.Http;
using NexusExamples;
using NexusFramework;

var examples = new (string Name, string Usage, Func<ExampleArgs, Task> Run)[]
{
    ("connect",   "connect",                                        ConnectExample.Run),
    ("payload",   "payload [local .elf/.bin]",                      PayloadExample.Run),
    ("system",    "system",                                         SystemExample.Run),
    ("fan",       "fan [threshold °C]",                             FanExample.Run),
    ("processes", "processes [target]",                             ProcessesExample.Run),
    ("memory",    "memory <target>",                                MemoryExample.Run),
    ("scan",      "scan [target] [int value]",                      ScanExample.Run),
    ("files",     "files",                                          FilesExample.Run),
    ("inject",    "inject <target> [--sprx local.sprx] [--elf /data/x.elf]", InjectionExample.Run),
    ("hooks",     "hooks [target] [blob.bin]",                      HooksExample.Run),
    ("debug",     "debug <target> [--bp 0xADDR] [--watch 0xADDR]",  DebuggerExample.Run),
    ("errors",    "errors",                                         ErrorHandlingExample.Run),
    ("cheats",    "cheats <target> <cheats.json|.shn> [mod# on|off]", CheatsExample.Run),
    ("discover",  "discover [--sweep]",                             DiscoveryExample.Run),
};

if (args.Length >= 1 && args[0].Equals("discover", StringComparison.OrdinalIgnoreCase))
    args = ["", .. args];

var example = args.Length >= 2
    ? examples.FirstOrDefault(e => e.Name.Equals(args[1], StringComparison.OrdinalIgnoreCase))
    : default;

if (example.Run is null)
{
    Console.WriteLine("Usage: dotnet run -- <ip> <example> [arguments] [--yes]");
    Console.WriteLine();
    foreach (var e in examples)
        Console.WriteLine($"  {e.Usage}");
    Console.WriteLine();
    Console.WriteLine("A target is a pid (82), a title id (CUSA00018 / PPSA01234) or a process name (eboot.bin).");
    return 1;
}

using var cts = new CancellationTokenSource();
Console.CancelKeyPress += (_, e) =>
{
    e.Cancel = true;
    cts.Cancel();
};

try
{
    await example.Run(new ExampleArgs(args[0], args.Skip(2).ToArray(), cts.Token));
    return 0;
}
catch (OperationCanceledException) when (cts.IsCancellationRequested)
{
    Console.WriteLine("Cancelled.");
    return 130;
}
catch (UsageException ex)
{
    Console.Error.WriteLine(ex.Message);
    return 1;
}
catch (NexusApiException ex)
{
    Console.Error.WriteLine($"'{ex.Command}' failed: {ex.Code}{(ex.Detail.Length > 0 ? $" - {ex.Detail}" : "")}");
    return 2;
}
catch (NexusFrameworkException ex)
{
    Console.Error.WriteLine($"{ex.GetType().Name}: {ex.Message}");
    return 2;
}
catch (HttpRequestException ex)
{
    Console.Error.WriteLine($"Network error: {ex.Message}");
    return 3;
}
