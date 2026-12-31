using NexusFramework;
using static NexusFramework.Definitions;

namespace NexusExamples;

public static class DebuggerExample
{
    public static async Task Run(ExampleArgs args)
    {
        await using var session = await NexusSession.OpenAsync(args.Ip);
        var api = session.Api;

        var target = await Targets.RequireAsync(api, args, args.Arg(0),
            "example attaches the debugger and stops the game for a moment");

        api.BreakpointHit += (_, e) => Console.WriteLine($"  [breakpoint] {e} hits={e.Hits}");
        api.WatchpointHit += (_, e) => Console.WriteLine($"  [watchpoint] {e} slot={e.WatchpointIndex}");
        api.ProcessStopped += (_, e) => Console.WriteLine($"  [stopped] {e}");
        api.ProcessException += (_, e) => Console.WriteLine($"  [exception] {e} fault=0x{e.FaultAddress:X} {e.Reason}");
        api.DebugSessionEnded += (_, e) => Console.WriteLine($"  [ended] {e.Type}");
        api.DebugListenerError += (_, ex) => Console.WriteLine($"  [listener] {ex.Message}");

        var status = await api.AttachDebugger(target.Target, stop: false, listen: true);
        Console.WriteLine($"Attached to pid {status.PID}: {status.State}, {status.Breakpoints} breakpoints, {status.Watchpoints} watchpoints");

        try
        {
            await Inspect(api, target);

            if (args.Option("bp") is { } bp)
                await TraceBreakpoint(api, ExampleArgs.ParseAddress(bp), args.Token);

            if (args.Option("watch") is { } watch)
                await FindWhatWrites(api, ExampleArgs.ParseAddress(watch), args.Token);
        }
        finally
        {
            status = await api.DetachDebugger();
            Console.WriteLine($"Detached ({status.State}).");
        }
    }

    private static async Task Inspect(Library api, ResolvedTarget target)
    {
        var threads = await api.GetDebugThreads();
        Console.WriteLine($"{threads.Count} threads, e.g. {string.Join(", ", threads.Take(5).Select(t => $"{t.Id} {t.Name}"))}");

        var status = await api.StopProcess();
        Console.WriteLine($"Stopped: thread {status.ThreadId} at 0x{status.PC:X}");

        try
        {
            var regs = await api.GetRegisters();
            Console.WriteLine($"  {regs}");

            var fp = await api.GetFloatRegisters();
            Console.WriteLine($"  xmm0 as float {fp.XmmAsFloat(0)}, as double {fp.XmmAsDouble(0)}, MXCSR 0x{fp.MXCSR:X}");

            var stack = await api.GetCallStack(max: 8);
            Console.WriteLine($"  call stack: {string.Join(" <- ", stack.Select(pc => $"0x{pc:X}"))}");

            foreach (var insn in await api.DecodeInstructions(regs.RIP, 4, target.Target))
                Console.WriteLine($"  0x{insn.Address:X} {Convert.ToHexString(insn.Bytes),-20} {insn.Kind}{(insn.Target is ulong to ? $" -> 0x{to:X}" : "")}");

            var step = await api.Step(count: 1);
            Console.WriteLine($"  stepped to 0x{step.PC:X}");
        }
        finally
        {
            await api.ContinueProcess();
            Console.WriteLine("Resumed.");
        }
    }

    private static async Task TraceBreakpoint(Library api, ulong address, CancellationToken token)
    {
        var bp = await api.SetBreakpoint(address, BreakpointMode.Trace);
        Console.WriteLine($"Breakpoint {bp.Id} at 0x{bp.Address:X} (replaced byte 0x{bp.Original:X2}); tracing for 10s...");

        try
        {
            await Task.Delay(TimeSpan.FromSeconds(10), token);
        }
        finally
        {
            var hits = (await api.GetBreakpoints()).FirstOrDefault(b => b.Id == bp.Id)?.Hits ?? 0;
            await api.RemoveBreakpoint(bp.Id);
            Console.WriteLine($"Breakpoint {bp.Id}: {hits} hits, removed.");
        }
    }

    private static async Task FindWhatWrites(Library api, ulong address, CancellationToken token)
    {
        Console.WriteLine($"Watching writes to 0x{address:X} for 10s - make the game change it...");

        token.ThrowIfCancellationRequested();
        var hits = await api.FindWhatWrites(address, 4, TimeSpan.FromSeconds(10));

        foreach (var (pc, count) in hits.OrderByDescending(h => h.Value))
            Console.WriteLine($"  0x{pc:X} x{count}");

        if (hits.Count == 0)
            Console.WriteLine("  nothing wrote to it.");
    }
}
