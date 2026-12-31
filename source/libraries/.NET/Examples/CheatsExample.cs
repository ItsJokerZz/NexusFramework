using NexusFramework;

namespace NexusExamples;

public static class CheatsExample
{
    public static async Task Run(ExampleArgs args)
    {
        string file = args.Arg(1) ?? throw new UsageException("Usage: cheats <target> <cheats.json|.shn> [mod# on|off]");

        CheatFile cheats = Library.ParseCheatFile(file, await File.ReadAllTextAsync(file, args.Token));
        Console.WriteLine($"{cheats.Name} ({cheats.TitleId} v{cheats.Version}, {cheats.Process}) by {string.Join(", ", cheats.Credits)}");

        await using var session = await NexusSession.OpenAsync(args.Ip);
        var api = session.Api;

        bool change = args.Arg(2) is not null;
        var target = change
            ? await Targets.RequireAsync(api, args, args.Arg(0), "example patches the game's code")
            : await Targets.ReadOnlyAsync(api, args.Arg(0) ?? throw new UsageException("Name the game: a pid or its title id."));

        if (!string.IsNullOrEmpty(cheats.TitleId) && !cheats.TitleId.Equals(target.Process.TitleId, StringComparison.OrdinalIgnoreCase))
            Console.WriteLine($"WARNING: the file is for {cheats.TitleId}, the target is {target.Process.TitleId}.");

        var states = new List<CheatState>();
        for (int i = 0; i < cheats.Mods.Count; i++)
        {
            var mod = cheats.Mods[i];
            var state = await api.GetCheatState(mod, target.Target);
            states.Add(state);
            Console.WriteLine($"  {i,3}. [{state,-8}] {mod.Name}{(mod.IsButton ? " (one-shot)" : "")} - {mod.Lines.Count} patch(es)");
        }

        if (!change)
            return;

        if (!int.TryParse(args.Arg(2), out int index) || index < 0 || index >= cheats.Mods.Count)
            throw new UsageException($"'{args.Arg(2)}' is not a cheat number (0-{cheats.Mods.Count - 1}).");

        bool enable = !string.Equals(args.Arg(3), "off", StringComparison.OrdinalIgnoreCase);

        if (states[index] == CheatState.Mismatch)
            throw new UsageException($"'{cheats.Mods[index].Name}' does not match this game's bytes; not changed.");

        await api.SetCheat(cheats.Mods[index], enable, target.Target);
        Console.WriteLine($"'{cheats.Mods[index].Name}' is now {await api.GetCheatState(cheats.Mods[index], target.Target)}.");
    }
}
