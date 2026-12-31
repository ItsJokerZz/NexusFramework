using System.Text.RegularExpressions;
using NexusFramework;
using static NexusFramework.Definitions;

namespace NexusExamples;

public sealed record ResolvedTarget(ProcessTarget Target, ProcessList Process)
{
    public int Pid => Process.PID;

    public override string ToString() =>
        $"pid {Process.PID} {Process.Exec}" + (Process.TitleId.Length > 0 ? $" ({Process.TitleId})" : "");
}

public static partial class Targets
{
    public static async Task<ResolvedTarget> RequireAsync(Library api, ExampleArgs args, string? spec, string whatHappens)
    {
        if (string.IsNullOrWhiteSpace(spec))
            throw new UsageException(
                "This example changes a process, so name it: a pid (82), a title id (CUSA00018) or a process name (eboot.bin). " +
                "It never defaults to the running app.");

        var process = await FindAsync(api, spec)
            ?? throw new UsageException($"No process matches '{spec}'. Run the 'processes' example to see them.");

        RefuseSystemProcess(process);

        var target = new ResolvedTarget(ProcessTarget.Pid(process.PID), process);

        Console.WriteLine();
        Console.WriteLine($"WARNING: this {whatHappens} in {target}.");
        Console.WriteLine("         A bad address or a call at the wrong moment crashes the game - save first.");
        Confirm(args);

        return target;
    }

    public static async Task<ResolvedTarget> ReadOnlyAsync(Library api, string? spec)
    {
        ProcessList? process;

        if (string.IsNullOrWhiteSpace(spec))
        {
            try
            {
                await api.GetProcessInfo();
            }
            catch (NexusApiException ex) when (ex.Code == ApiErrorCode.NoOpenApp)
            {
                throw new UsageException("No game is running. Start one, or name a target.");
            }

            if (ShellUI_TIDs.Contains(api.Process.TitleID) || api.Process.PID <= 0)
                throw new UsageException("No game is running (the home screen is left alone). Start one, or name a target.");

            process = await FindAsync(api, api.Process.PID.ToString());
        }
        else
            process = await FindAsync(api, spec);

        if (process is null)
            throw new UsageException($"No process matches '{spec}'. Run the 'processes' example to see them.");

        RefuseSystemProcess(process);
        return new ResolvedTarget(ProcessTarget.Pid(process.PID), process);
    }

    public static async Task<ProcessList?> FindAsync(Library api, string spec)
    {
        await api.GetProcessList();
        var list = api.ProcessList;

        if (int.TryParse(spec, out int pid))
            return list.FirstOrDefault(p => p.PID == pid);

        if (TitleIdPattern().IsMatch(spec))
            return list.Where(p => p.TitleId.Equals(spec, StringComparison.OrdinalIgnoreCase))
                       .OrderBy(p => p.PID)
                       .FirstOrDefault();

        return list.FirstOrDefault(p => p.Exec.Equals(spec, StringComparison.OrdinalIgnoreCase));
    }

    public static bool IsSystemProcess(ProcessList p) =>
        p.PID <= 1 ||
        string.IsNullOrEmpty(p.Exec) ||
        p.Exec.StartsWith("Sce", StringComparison.OrdinalIgnoreCase) ||
        p.Exec.Contains("syscore", StringComparison.OrdinalIgnoreCase) ||
        ShellUI_TIDs.Contains(p.TitleId) ||
        p.TitleId.StartsWith("NPXS", StringComparison.OrdinalIgnoreCase);

    private static void RefuseSystemProcess(ProcessList p)
    {
        if (IsSystemProcess(p))
            throw new UsageException(
                $"pid {p.PID} ({(p.Exec.Length > 0 ? p.Exec : "kernel")}) is a system process; these examples leave those alone. Name a game.");
    }

    private static void Confirm(ExampleArgs args)
    {
        if (args.Yes)
            return;

        if (Console.IsInputRedirected)
            throw new UsageException("Input is redirected: pass --yes to confirm.");

        Console.Write("Continue? [y/N] ");
        string answer = (Console.ReadLine() ?? "").Trim();

        if (!answer.Equals("y", StringComparison.OrdinalIgnoreCase) && !answer.Equals("yes", StringComparison.OrdinalIgnoreCase))
            throw new UsageException("Stopped; nothing was changed.");
    }

    [GeneratedRegex("^[A-Za-z]{4}[0-9]{5}$")]
    private static partial Regex TitleIdPattern();
}
