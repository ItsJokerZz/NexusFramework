namespace NexusExamples;

public static class SystemExample
{
    public static async Task Run(ExampleArgs args)
    {
        await using var session = await NexusSession.OpenAsync(args.Ip);
        var api = session.Api;

        await api.GetSystemStats();
        await Task.Delay(1000, args.Token);
        var stats = await api.GetSystemStats();

        Console.WriteLine($"CPU {stats.CpuTemp}°C, SoC {stats.SocTemp}°C");
        Console.WriteLine($"CPU load {stats.CpuAverage:F1}% (cores: {string.Join(" ", stats.CpuCores.Select(c => $"{c:F0}%"))}), {stats.Threads} threads");
        Console.WriteLine($"RAM {stats.RamUsedMB}/{stats.RamTotalMB} MB, VRAM {stats.VramUsedMB}/{stats.VramTotalMB} MB");

        foreach (var mount in await api.GetStorage())
            Console.WriteLine($"  {mount.MountPoint,-24} {mount.Type,-8} {mount.Free / 1048576,8:N0} MB free of {mount.Total / 1048576:N0}{(mount.ReadOnly ? " (read-only)" : "")}");

        foreach (var user in await api.GetUsers())
            Console.WriteLine($"User {user.Id:X8} {user.Name}{(user.Foreground ? " (foreground)" : "")}");

        var apps = await api.GetAppList(details: true);
        Console.WriteLine($"{apps.Count} installed titles, e.g. {string.Join(", ", apps.Take(5))}");

        await api.SendNotification("Hello from the NexusFramework examples", subMessage: $"{stats.CpuTemp}°C");

        await api.LogMessage("examples: system example ran");
    }
}
