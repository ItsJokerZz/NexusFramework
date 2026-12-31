using NexusFramework;
using static NexusFramework.Definitions;

namespace NexusExamples;

public static class HooksExample
{
    public static async Task Run(ExampleArgs args)
    {
        await using var session = await NexusSession.OpenAsync(args.Ip);
        var api = session.Api;

        string? blobPath = args.Arg(1);

        if (blobPath is null)
        {
            Print(await api.GetHooks(allProcesses: true));
            return;
        }

        if (!File.Exists(blobPath))
            throw new UsageException($"No such file: {blobPath}. Build it with: make -C source/test_hook");

        var target = await Targets.RequireAsync(api, args, args.Arg(0),
            $"example installs the hook blob {Path.GetFileName(blobPath)} (its hooks patch the game's code)");
        var proc = target.Target;

        InstalledHooks installed;
        try
        {
            installed = await api.InstallHooks(blobPath, proc);
        }
        catch (NexusApiException ex)
        {
            Console.WriteLine($"Not installed: {ex.Code} {ex.Detail}");
            return;
        }

        Console.WriteLine($"{installed.Name} at 0x{installed.Base:X} ({installed.Size:N0} bytes), _start returned {installed.StartResult}");

        foreach (var (name, address) in installed.Imports)
            Console.WriteLine($"  import {name} -> 0x{address:X}");

        foreach (var hook in installed.Hooks)
            Console.WriteLine(hook.Placed
                ? $"  hook {hook.Name}: 0x{hook.Original:X} -> 0x{hook.Hook:X}, original via 0x{hook.Trampoline:X}"
                : $"  hook {hook.Name}: NOT placed - {hook.Error}");

        Print(await api.GetHooks(proc));

        Console.Write("Hooks are live. Press Enter to take them out... ");
        if (!Console.IsInputRedirected)
            Console.ReadLine();
        Console.WriteLine();

        await Uninstall(api, installed, proc, args.Token);
    }

    private static async Task Uninstall(Library api, InstalledHooks installed, ProcessTarget proc, CancellationToken token)
    {
        for (int attempt = 1; ; attempt++)
        {
            var removed = await api.UninstallHooks(installed, proc);

            foreach (var hook in removed.Hooks)
                Console.WriteLine($"  {hook.Name} at 0x{hook.Address:X}: {(hook.Restored ? "restored" : $"NOT restored - {hook.Error}")}");

            if (removed.Freed)
            {
                Console.WriteLine($"Uninstalled{(removed.StopResult is long r ? $", _stop returned {r}" : "")}.");
                return;
            }

            Console.WriteLine($"Still mapped: {removed.Note}");
            if (attempt == 5)
            {
                Console.WriteLine($"Giving up for now; UninstallHooks(0x{installed.Base:X}) later finishes the job.");
                return;
            }

            await Task.Delay(TimeSpan.FromSeconds(2), token);
        }
    }

    private static void Print(HookList hooks)
    {
        Console.WriteLine($"{hooks.Blobs.Count} blob(s), {hooks.Detours.Count} detour(s):");

        foreach (var blob in hooks.Blobs)
        {
            Console.WriteLine($"  pid {blob.Pid} {blob.Name} at 0x{blob.Base:X} ({blob.Size:N0} bytes){(blob.HasStop ? ", has _stop" : "")}");
            foreach (var hook in blob.Hooks)
                Console.WriteLine($"    {hook.Name}: 0x{hook.Original:X} -> 0x{hook.Hook:X}");
        }

        foreach (var d in hooks.Detours)
            Console.WriteLine($"  pid {d.Pid} detour 0x{d.Address:X} -> 0x{d.Destination:X} (trampoline 0x{d.Trampoline:X}, {d.Size} bytes moved)");
    }
}
