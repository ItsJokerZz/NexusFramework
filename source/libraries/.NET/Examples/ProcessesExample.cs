using NexusFramework;
using static NexusFramework.Definitions;

namespace NexusExamples;

public static class ProcessesExample
{
    public static async Task Run(ExampleArgs args)
    {
        await using var session = await NexusSession.OpenAsync(args.Ip);
        var api = session.Api;

        await api.GetProcessList();

        Console.WriteLine($"{"PID",6} {"AID",10} {"TITLE",-10} {"THR",4} {"STATE",-6} EXEC");
        foreach (var p in api.ProcessList.OrderBy(p => p.PID))
            Console.WriteLine($"{p.PID,6} {(p.AppId > 0 ? p.AppId.ToString("X8") : ""),10} {p.TitleId,-10} {p.Threads,4} {p.State,-6} {p.Exec}{(p.Debugged ? " [debugged]" : "")}");

        var target = await Targets.ReadOnlyAsync(api, args.Arg(0));
        Console.WriteLine();
        Console.WriteLine($"Target: {target}");

        var details = await api.GetProcessDetails(target.Target);
        Console.WriteLine($"  {details.Name} ({details.TitleId}) started {details.StartTime.LocalDateTime}, " +
                          $"{details.Threads} threads, {details.ModuleCount} modules, {details.MappedBytes / 1048576:N0} MB in {details.MapCount} maps");
        Console.WriteLine($"  executable {details.ExecutableName} at 0x{details.BaseAddress:X}");

        if (target.Process.TitleId.Length > 0)
        {
            var byTitle = await api.GetProcessDetails(ProcessTarget.TitleId(target.Process.TitleId));
            Console.WriteLine($"  by title id {target.Process.TitleId}: pid {byTitle.PID}");
        }

        var exe = await api.GetBaseAddress(target.Target);
        Console.WriteLine($"  {exe.Module}: 0x{exe.Base:X}-0x{exe.End:X} ({exe.Size:N0} bytes), entry 0x{exe.Entry:X}");

        var threads = await api.GetProcessThreads(target.Target);
        Console.WriteLine($"  {threads.Count} threads:");
        foreach (var t in threads.Take(8))
            Console.WriteLine($"    {t.Id,7} {t.Name,-28} {(t.Detailed ? $"{t.State} prio {t.Priority} {t.WaitChannel}" : "")} cpu {t.RuntimeMicroseconds / 1000:N0} ms");

        var maps = await api.GetVirtualMemoryMaps(target.Target) ?? [];
        Console.WriteLine($"  {maps.Length} mappings:");
        foreach (var m in maps.Take(10))
            Console.WriteLine($"    0x{m.Start:X12}-0x{m.End:X12} {Protection(m.Protection)} {m.Name}");

        var modules = await api.GetModules(target.Target);
        Console.WriteLine($"  {modules.Count} modules: {string.Join(", ", modules.Take(10).Select(m => m.Name))}");
    }

    internal static string Protection(uint prot) =>
        $"{((prot & (uint)MemoryProtection.Read) != 0 ? 'r' : '-')}" +
        $"{((prot & (uint)MemoryProtection.Write) != 0 ? 'w' : '-')}" +
        $"{((prot & (uint)MemoryProtection.Execute) != 0 ? 'x' : '-')}";
}
