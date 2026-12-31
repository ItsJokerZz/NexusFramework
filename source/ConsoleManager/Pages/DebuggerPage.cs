using System.Windows;
using System.Windows.Controls;
using Microsoft.Win32;
using NexusFramework;
using static NexusFramework.Definitions;

namespace ConsoleManager.Pages;

public sealed class DebuggerPage : UserControl, IPage
{
    private const int CodeLines = 40, MostEvents = 500;

    private sealed record Register(string Name, string Value, string Set);

    private static readonly (string Text, BreakpointMode Mode)[] Modes = [("Stop there", BreakpointMode.Break), ("Only log it", BreakpointMode.Trace), ("Stop once", BreakpointMode.Once)];
    private static readonly (string Text, WatchpointType Type)[] Accesses = [("Writes", WatchpointType.Write), ("Reads and writes", WatchpointType.ReadWrite), ("Runs", WatchpointType.Execute)];

    private readonly ProcessPicker process = new() { Width = 260 };
    private readonly TextBlock state = Ui.Text("", "Heading"), detail = Ui.Text("");
    private readonly CheckBox stopNow = new() { Content = "Stop on attach" };
    private readonly Button attach, detach, resume, stop, step, over, leave, runTo, dump;
    private readonly WrapPanel stepping;

    private readonly TextBox codeAt, codeText = Ui.Box("New instruction, such as nop or mov eax, 1");
    private readonly Table<Instruction> code;
    private readonly HexEditor memory;
    private readonly ComboBox registerSet = Ui.Pick(["General", "Float and vector", "Debug", "Segments"]);
    private readonly TextBlock registerText = Ui.Text("");
    private readonly Table<Register> registers = new(("Register", 90, r => r.Name), ("Value", 0, r => r.Value));
    private readonly Table<DebugThread> threads = new(("Thread", 0, t => t.Name.Length > 0 ? t.Name : "Unnamed"), ("ID", 72, t => t.Id.ToString()), ("PC", 112, t => Ui.Hex(t.PC)),
        ("State", 90, t => t.Suspended ? "Suspended" : t.IsStopThread ? "Stopped" : t.WaitChannel));
    private readonly Table<CallFrame> frames;
    private readonly Table<Breakpoint> breakpoints = new(("Address", 0, b => Ui.Hex(b.Address)), ("Mode", 58, b => b.Mode.ToString()), ("Only when", 100, b => b.Condition),
        ("Hits", 52, b => b.Hits.ToString("N0")), ("On", 44, b => b.Enabled ? "Yes" : "No"));
    private readonly Table<Watchpoint> watchpoints = new(("Address", 0, w => Ui.Hex(w.Address)), ("Bytes", 54, w => w.Length.ToString()), ("On", 78, w => w.Type.ToString()),
        ("Mode", 58, w => w.Mode.ToString()), ("Hits", 52, w => w.Hits.ToString("N0")));
    private readonly Table<DebugEvent> events = new(("#", 46, e => e.Id.ToString()), ("What", 0, Describe), ("Thread", 96, e => e.ThreadName.Length > 0 ? e.ThreadName : e.ThreadId > 0 ? e.ThreadId.ToString() : ""), ("PC", 110, e => e.PC > 0 ? Ui.Hex(e.PC) : ""));
    private readonly TextBox breakAt = Ui.Box("0x...", mono: true), breakWhen = Ui.Box("Only when, such as rax == 5"), watchAt = Ui.Box("0x...", mono: true), watchLength = Ui.Box("Bytes", "4");
    private readonly ComboBox breakMode = Ui.Pick(Modes.Select(m => m.Text)), watchMode = Ui.Pick(Modes.Take(2).Select(m => m.Text)), watchKind = Ui.Pick(Accesses.Select(a => a.Text));

    private readonly List<DebugEvent> seen = [];
    private DebuggerStatus status = new();
    private Library? listening;
    private int thread;
    private bool drawing;

    private static Session Session => Session.Current;
    private static Library Api => Session.Current.Api;
    private int? Thread => thread > 0 ? thread : null;
    private ProcessTarget Target => status.Attached ? ProcessTarget.Pid(status.PID) : process.Target;

    public DebuggerPage()
    {
        attach = Ui.Button("Attach", Attach, "Could not attach", "Primary");
        detach = Ui.Button("Detach", Detach, "Could not detach");
        resume = Ui.Button("Continue", () => Control(() => Api.ContinueProcess()), "Could not continue", "Primary");
        stop = Ui.Button("Stop", () => Control(Api.StopProcess), "Could not stop it", "Primary");
        step = Ui.Button("Step", () => Move(() => Api.Step(Thread)), "Could not step");
        over = Ui.Button("Step over", () => Move(() => Api.StepOver(Thread)), "Could not step");
        leave = Ui.Button("Step out", () => Move(() => Api.StepOut(Thread)), "Could not step");
        runTo = Ui.Button("Run to", RunTo, "Could not run there");
        dump = Ui.Button("Save dump", Dump, "Could not save the dump");
        stepping = Ui.Wrap(resume, stop, step, over, leave, runTo, dump, detach);
        stepping.VerticalAlignment = VerticalAlignment.Center;
        stepping.Margin = new Thickness(0, 6, 0, 0);

        var words = Ui.Stack(state, detail);
        detail.Margin = new Thickness(0, 2, 0, 0);
        var start = Ui.Line(process, stopNow, attach);
        start.VerticalAlignment = VerticalAlignment.Center;
        var bar = new DockPanel();
        var controls = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
        controls.Children.Add(start);
        controls.Children.Add(stepping);
        DockPanel.SetDock(controls, Dock.Right);
        bar.Children.Add(controls);
        bar.Children.Add(words);

        codeAt = Ui.Box("Address, 0x...", mono: true, enter: () => _ = Shell.Try(() => LoadCode(Ui.Address(codeAt!.Text)), "Could not read the code"));
        code = new Table<Instruction>(("Address", 118, i => (i.Address == status.PC && status.State == DebugState.Stopped ? "▶ " : "") + Ui.Hex(i.Address)), ("Instruction", 0, i => i.Text), ("Bytes", 150, i => Ui.Hex(i.Bytes)));
        frames = new Table<CallFrame>(("Address", 0, f => Ui.Hex(f.PC)), ("Stack", 130, f => Ui.Hex(f.SP)), ("Frame", 130, f => Ui.Hex(f.FP)));
        memory = new HexEditor((address, length) => Api.ReadMemoryPartial(address, (uint)length, Target), (address, bytes) => Api.WriteMemory(address, bytes, Target));

        BuildMenus();

        var left = new Sections().Add("Code", Ui.Filled(
                Ui.Line(codeAt, Ui.Button("Read", () => LoadCode(Ui.Address(codeAt.Text)), "Could not read the code", "Primary"), Ui.Button("At PC", () => LoadCode(status.PC), "Could not read the code")),
                code, Ui.Line(codeText, Ui.Button("Assemble", Assemble, "Could not assemble it"))))
            .Add("Memory", memory).Start();
        var right = new Sections().Add("Registers", Ui.Filled(Ui.Line(registerSet, registerText, Ui.Icon("\uE72C", "Reload", LoadRegisters, "Could not read the registers")), registers))
            .Add("Call stack", frames, LoadFrames).Add("Threads", threads, LoadThreads).Start();
        var low = new Sections()
            .Add("Breakpoints", Ui.Filled(Ui.Stack(Ui.Line(breakAt, breakMode), Ui.Line(breakWhen, Ui.Button("Add", AddBreakpoint, "Could not add it", "Primary"), Ui.Button("Remove all", ClearBreakpoints, "Could not remove them"))), breakpoints), LoadBreakpoints)
            .Add("Watchpoints", Ui.Filled(Ui.Stack(Ui.Line(watchAt, watchLength, watchKind), Ui.Line(watchMode, Ui.Button("Add", AddWatchpoint, "Could not add it", "Primary"), Ui.Button("Remove all", ClearWatchpoints, "Could not remove them"))), watchpoints), LoadWatchpoints)
            .Add("Events", Ui.Filled(new Border(), events, Ui.Button("Clear", () => { seen.Clear(); events.Fill(seen); return Task.CompletedTask; }, ""))).Start();
        registerSet.SelectionChanged += async (_, _) => await Shell.Try(LoadRegisters, "Could not read the registers");
        registerText.TextTrimming = TextTrimming.CharacterEllipsis;

        Content = Ui.Rows((0, Ui.Card("", "", bar)), (1, Ui.Columns((1.2, Ui.Card("", "", left)), (1, Ui.Rows((1, Ui.Card("", "", right)), (1, Ui.Card("", "", low)))))));
        Draw();
    }

    public async Task Show()
    {
        Listen();
        await process.Load();
        await Apply(await Api.GetDebuggerStatus(), true);
    }

    private void Listen()
    {
        if (listening == Api) return;
        if (listening != null) listening.DebugEventReceived -= OnEvent;
        listening = Api;
        listening.DebugEventReceived += OnEvent;
    }

    private void OnEvent(object? sender, DebugEvent e) => Dispatcher.BeginInvoke(async () =>
    {
        if (sender is Library api && api != Api) return;
        seen.Insert(0, e);
        if (seen.Count > MostEvents) seen.RemoveAt(seen.Count - 1);
        events.Fill(seen, (a, b) => a.Id == b.Id);
        if (e.Type is DebugEventType.Trace or DebugEventType.WatchTrace) return;

        if (e.Type == DebugEventType.Exited) Shell.Toast("The process ended", $"PID {e.PID}", Tone.Warn);
        await Shell.Try(async () => await Apply(await Api.GetDebuggerStatus()), "Could not read the debugger's state");
    });

    private static string Describe(DebugEvent e) => e.Type switch
    {
        DebugEventType.Breakpoint or DebugEventType.Trace => $"Breakpoint {e.BreakpointId}",
        DebugEventType.Watchpoint or DebugEventType.WatchTrace => $"Watchpoint {e.WatchpointIndex} at {Ui.Hex(e.Address)}",
        DebugEventType.Signal or DebugEventType.Exception => $"Signal {e.Signal}" + (e.FaultAddress > 0 ? $", at {Ui.Hex(e.FaultAddress)}" : "") + (e.DumpPath.Length > 0 ? $", dump in {e.DumpPath}" : ""),
        _ => e.Reason.Length > 0 ? $"{e.Type}, {e.Reason}" : e.Type.ToString(),
    };

    private void Draw()
    {
        bool on = status.Attached, stopped = on && status.State == DebugState.Stopped;
        ((FrameworkElement)attach.Parent).Visibility = on ? Visibility.Collapsed : Visibility.Visible;
        stepping.Visibility = on ? Visibility.Visible : Visibility.Collapsed;
        resume.Visibility = step.Visibility = over.Visibility = leave.Visibility = runTo.Visibility = stopped ? Visibility.Visible : Visibility.Collapsed;
        stop.Visibility = on && !stopped ? Visibility.Visible : Visibility.Collapsed;

        state.Text = !on ? "Not attached" : stopped ? status.Signal > 0 ? $"Stopped on signal {status.Signal}" : "Stopped" : "Running";
        detail.Text = !on ? "Pick a process and attach to it"
            : $"PID {status.PID}" + (stopped ? $"   ·   thread {status.ThreadId}   ·   {Ui.Hex(status.PC)}" : "") ;
    }

    private async Task Apply(DebuggerStatus now, bool all = false)
    {
        var before = status;
        status = now;
        Session.Debugging = now.Attached;
        Draw();

        if (!now.Attached)
        {
            registers.ItemsSource = threads.ItemsSource = frames.ItemsSource = breakpoints.ItemsSource = watchpoints.ItemsSource = null;
            registerText.Text = "";
            thread = 0;
            return;
        }

        bool stopped = now.State == DebugState.Stopped;
        bool moved = before.State != now.State || before.PC != now.PC || before.ThreadId != now.ThreadId || !before.Attached;
        if (moved && stopped) thread = now.ThreadId;
        if (!before.Attached) Api.StartDebugEventListener(now.LastEvent);

        await LoadBreakpoints();
        await LoadWatchpoints();
        if (!moved && !all) return;
        await LoadRegisters();
        await LoadThreads();
        if (!stopped)
        {
            if (code.Items.Count == 0) await LoadCode((await Api.GetBaseAddress(Target)).Entry);
            return;
        }
        await LoadFrames();
        await LoadCode(now.PC);
    }

    private async Task Attach()
    {
        Listen();
        await Apply(await Api.AttachDebugger(process.Target, stopNow.IsChecked == true), true);
    }

    private async Task Detach() => await Apply(await Api.DetachDebugger());
    private async Task Control(Func<Task<DebuggerStatus>> work) => await Apply(await work());

    private async Task Move(Func<Task<DebugEvent>> work)
    {
        await work();
        await Apply(await Api.GetDebuggerStatus(), true);
    }

    private async Task RunTo()
    {
        var values = await Shell.Prompt("Run to an address", "The process continues until it gets there.", "Run", new Field("Address", code.Picked != null ? Ui.Hex(code.Picked.Address) : "", "0x..."));
        if (values != null) await Apply(await Api.RunTo(Ui.Address(values[0])));
    }

    private async Task Dump()
    {
        const string small = "Registers, stacks and code", full = "All of its memory", off = "Off", on = "Save a small one";
        var values = await Shell.Prompt("Save a dump", "A core file for gdb, LLDB or IDA, written to the console. The process waits meanwhile; a full one takes minutes.", "Save",
            new Field("What to keep", small, Choices: [small, full]), new Field("When the game crashes", status.CrashDumps ? on : off, Choices: [off, on]));
        if (values == null) return;

        await Api.SetCrashDumps(values[1] == on);
        var saved = await Api.DumpProcess(values[0] == full);
        Shell.Toast("Dump saved", $"{saved.Path}, {Shell.Size(saved.Size)}");
        status = await Api.GetDebuggerStatus();
    }

    private void BuildMenus()
    {
        code.Menu("Break here", async i => { await Api.SetBreakpoint(i.Address); await LoadBreakpoints(); }, "Could not add it");
        code.Menu("Run to here", async i => await Apply(await Api.RunTo(i.Address)), "Could not run there");
        code.Menu("Follow", i => LoadCode(i.Target ?? i.MemoryAddress ?? throw new InvalidOperationException("This instruction leads nowhere fixed.")), "Could not follow it");
        code.Menu("Change", i => { codeAt.Text = Ui.Hex(i.Address); codeText.Text = i.Text; codeText.Focus(); return Task.CompletedTask; }, "");
        code.Menu("Fill with nop", async i =>
        {
            if (!await Shell.Ask("Remove this instruction?", $"{i.Text} is replaced with nop.", "Replace", true)) return;
            await Api.WriteMemory(i.Address, Enumerable.Repeat((byte)0x90, i.Length).ToArray(), Target);
            await LoadCode(Ui.Address(codeAt.Text));
        }, "Could not write it");
        code.Menu("Copy address", i => { Shell.Copy(Ui.Hex(i.Address), "Address"); return Task.CompletedTask; }, "");
        code.Opened += i => _ = Shell.Try(async () => { await Api.SetBreakpoint(i.Address); await LoadBreakpoints(); }, "Could not add it");

        registers.Opened += r => _ = Shell.Try(() => Edit(r), "Could not change it");
        registers.Menu("Change", Edit, "Could not change it");
        registers.Menu("View memory there", r => memory.Go(Ui.Address(r.Value)), "Could not read");
        registers.Menu("Copy value", r => { Shell.Copy(r.Value, "Value"); return Task.CompletedTask; }, "");

        threads.Opened += t => _ = Shell.Try(() => Show(t), "Could not read the thread");
        threads.Menu("Show registers", Show, "Could not read the thread");
        threads.Menu("Suspend", async t => { await Api.SuspendThread(t.Id); await LoadThreads(); }, "Could not suspend it");
        threads.Menu("Resume", async t => { await Api.ResumeThread(t.Id); await LoadThreads(); }, "Could not resume it");

        frames.Opened += f => _ = Shell.Try(() => LoadCode(f.PC), "Could not read the code");
        frames.Menu("Show code", f => LoadCode(f.PC), "Could not read the code");
        frames.Menu("Run to here", async f => await Apply(await Api.RunTo(f.PC)), "Could not run there");
        frames.Menu("View its stack", f => memory.Go(f.SP), "Could not read");

        breakpoints.Opened += b => _ = Shell.Try(() => LoadCode(b.Address), "Could not read the code");
        breakpoints.Menu("Show code", b => LoadCode(b.Address), "Could not read the code");
        breakpoints.Menu("Turn on or off", async b => { await Api.EnableBreakpoint(b.Id, !b.Enabled); await LoadBreakpoints(); }, "Could not change it");
        breakpoints.Menu("Remove", async b => { await Api.RemoveBreakpoint(b.Id); await LoadBreakpoints(); }, "Could not remove it");

        watchpoints.Menu("View memory", w => memory.Go(w.Address), "Could not read");
        watchpoints.Menu("Remove", async w => { await Api.ClearWatchpoint(w.Index); await LoadWatchpoints(); }, "Could not remove it");

        events.Opened += e => { if (e.PC > 0) _ = Shell.Try(() => LoadCode(e.PC), "Could not read the code"); };
        events.Menu("Show code", e => LoadCode(e.PC), "Could not read the code");
        events.Menu("Registers then", e =>
        {
            if (e.Registers == null) throw new InvalidOperationException("This event has no registers.");
            var table = new Table<Register>(("Register", 90, r => r.Name), ("Value", 0, r => r.Value));
            table.Fill(e.Registers.ToDictionary().Select(r => new Register(r.Key, Ui.Hex(r.Value), "")));
            Shell.Sheet($"Registers at event {e.Id}", table, 420, 520);
            return Task.CompletedTask;
        }, "Nothing to show");
    }

    private async Task LoadCode(ulong address)
    {
        if (address == 0) return;
        codeAt.Text = Ui.Hex(address);
        code.Fill(await Api.DecodeInstructions(address, CodeLines, Target), (a, b) => a.Address == b.Address);
        if (code.Items.Count > 0) code.ScrollIntoView(code.Items[0]);
    }

    private async Task Assemble()
    {
        ulong address = code.Picked?.Address ?? Ui.Address(codeAt.Text);
        string text = codeText.Text.Trim();
        if (text.Length == 0) throw new InvalidOperationException("Type an instruction first.");
        var made = await Api.Assemble(text, address);
        if (!await Shell.Ask($"Write {Shell.Count(made.Bytes.Length, "byte")} at {Ui.Hex(address)}?", $"{text}\n{Ui.Hex(made.Bytes)}", "Write", true)) return;
        await Api.WriteAssembly(address, text, Target);
        await LoadCode(Ui.Address(codeAt.Text));
    }

    private Task Show(DebugThread picked)
    {
        thread = picked.Id;
        return LoadRegisters();
    }

    private async Task LoadRegisters()
    {
        if (!status.Attached || drawing) return;
        drawing = true;
        try
        {
            var rows = new List<Register>();
            switch (registerSet.SelectedIndex)
            {
                case 0:
                    rows.AddRange((await Api.GetRegisters(Thread)).ToDictionary().Select(r => new Register(r.Key, Ui.Hex(r.Value), r.Key)));
                    break;
                case 1:
                    var real = await Api.GetFloatRegisters(Thread);
                    rows.AddRange(real.XMM.Select((v, i) => new Register($"XMM{i}", v, $"XMM{i}")));
                    rows.AddRange(real.YMMHigh.Select((v, i) => new Register($"YMM{i} high", v, $"YMM_HIGH{i}")));
                    rows.AddRange(real.ST.Select((v, i) => new Register($"ST{i}", v, $"ST{i}")));
                    rows.Add(new Register("MXCSR", $"0x{real.MXCSR:X}", "MXCSR"));
                    rows.Add(new Register("FCW", $"0x{real.FCW:X}", "FCW"));
                    rows.Add(new Register("FSW", $"0x{real.FSW:X}", "FSW"));
                    break;
                case 2:
                    var d = await Api.GetDebugRegisters(Thread);
                    rows.AddRange(new[] { ("DR0", d.DR0), ("DR1", d.DR1), ("DR2", d.DR2), ("DR3", d.DR3), ("DR6", d.DR6), ("DR7", d.DR7) }.Select(r => new Register(r.Item1, Ui.Hex(r.Item2), r.Item1)));
                    break;
                default:
                    var bases = await Api.GetSegmentBases(Thread);
                    rows.Add(new Register("FS base", Ui.Hex(bases.FS), "FS"));
                    rows.Add(new Register("GS base", Ui.Hex(bases.GS), "GS"));
                    break;
            }
            registers.Fill(rows, (a, b) => a.Name == b.Name);
            int read = thread > 0 ? thread : status.ThreadId;
            registerText.Text = read > 0 ? "Thread " + read : "While running";
        }
        catch (NexusDebuggerStateException)
        {
            registers.ItemsSource = null;
            registerText.Text = "Stop the process to read them";
        }
        finally
        {
            drawing = false;
        }
    }

    private async Task Edit(Register register)
    {
        var values = await Shell.Prompt("Change " + register.Name, registerSet.SelectedIndex == 1 ? "A hex value, or a number like 1.5 for an XMM register." : "", "Change", new Field("Value", register.Value));
        if (values == null || values[0].Trim() == register.Value) return;
        string value = values[0].Trim();

        switch (registerSet.SelectedIndex)
        {
            case 0: await Api.SetRegister(register.Set, Ui.Address(value), Thread); break;
            case 1 when register.Set.StartsWith("XMM") && !value.StartsWith("0x", StringComparison.OrdinalIgnoreCase):
                await Api.SetFloatRegister(register.Set, BitConverter.ToSingle(Values.Parse(ScanValueType.F32, value)), Thread);
                break;
            case 1: await Api.SetFloatRegisters(new Dictionary<string, string> { [register.Set] = value }, Thread); break;
            case 2: await Api.SetDebugRegisters(new Dictionary<string, ulong> { [register.Set] = Ui.Address(value) }); break;
            default: await Api.SetSegmentBases(register.Set == "FS" ? Ui.Address(value) : null, register.Set == "GS" ? Ui.Address(value) : null, Thread); break;
        }
        await LoadRegisters();
    }

    private async Task LoadThreads()
    {
        if (status.Attached) threads.Fill(await Api.GetDebugThreads(), (a, b) => a.Id == b.Id);
    }

    private async Task LoadFrames()
    {
        if (status.Attached && status.State == DebugState.Stopped) frames.Fill(await Api.GetCallFrames(Thread));
        else frames.ItemsSource = null;
    }

    private async Task LoadBreakpoints()
    {
        if (status.Attached) breakpoints.Fill(await Api.GetBreakpoints(), (a, b) => a.Id == b.Id);
    }

    private async Task LoadWatchpoints()
    {
        if (status.Attached) watchpoints.Fill((await Api.GetWatchpoints()).Where(w => w.Used), (a, b) => a.Index == b.Index);
    }

    private void NeedAttached()
    {
        if (!status.Attached) throw new InvalidOperationException("Attach to a process first.");
    }

    private async Task AddBreakpoint()
    {
        NeedAttached();
        await Api.SetBreakpoint(Ui.Address(breakAt.Text), Modes[breakMode.SelectedIndex].Mode, condition: breakWhen.Text.Trim() is { Length: > 0 } when ? when : null);
        breakAt.Clear();
        breakWhen.Clear();
        await LoadBreakpoints();
    }

    private async Task AddWatchpoint()
    {
        NeedAttached();
        if (!int.TryParse(watchLength.Text.Trim(), out int length) || length is < 1 or > 65536) throw new InvalidOperationException("Watch 1 to 65536 bytes.");
        await Api.SetWatchpoint(Ui.Address(watchAt.Text), length, Accesses[watchKind.SelectedIndex].Type, Modes[watchMode.SelectedIndex].Mode);
        watchAt.Clear();
        await LoadWatchpoints();
    }

    private async Task ClearBreakpoints()
    {
        NeedAttached();
        await Api.ClearBreakpoints();
        await LoadBreakpoints();
    }

    private async Task ClearWatchpoints()
    {
        NeedAttached();
        await Api.ClearWatchpoints();
        await LoadWatchpoints();
    }
}
