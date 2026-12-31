using System.Windows;
using System.Windows.Controls;
using System.Windows.Threading;
using Microsoft.Win32;
using NexusFramework;
using static NexusFramework.Definitions;

namespace ConsoleManager.Pages;

public sealed class MemoryPage : UserControl, IPage
{
    private const int MostResults = 500;

    private static readonly (string Text, ScanCompare Compare)[] Compares =
    [
        ("Equal to", ScanCompare.Exact), ("Not equal to", ScanCompare.NotEqual), ("Bigger than", ScanCompare.Bigger), ("Smaller than", ScanCompare.Smaller),
        ("Between", ScanCompare.Between), ("Unknown value", ScanCompare.Unknown), ("Increased", ScanCompare.Increased), ("Decreased", ScanCompare.Decreased),
        ("Increased by", ScanCompare.IncreasedBy), ("Decreased by", ScanCompare.DecreasedBy), ("Changed", ScanCompare.Changed), ("Unchanged", ScanCompare.Unchanged),
    ];

    private readonly ProcessPicker process = new() { Width = 200 };
    private readonly HexEditor editor;
    private readonly Sections side = new();

    private readonly ComboBox scanType = Ui.Pick(Values.Names, 2), compare = Ui.Pick(Compares.Select(c => c.Text)), scanWhere = Ui.Pick(["Writable memory", "All memory"]);
    private readonly TextBox scanValue, scanSecond;
    private readonly Button first, next, cancel;
    private readonly TextBlock scanText = Ui.Text("");
    private readonly Table<ScanResult> results = new(("Value", 0, r => r.Value), ("Before", 90, r => r.PreviousValue ?? ""), ("Address", 126, r => Ui.Hex(r.Address)));

    private readonly TextBox watchAddress = Ui.Box("0x...", mono: true), watchLabel = Ui.Box("Label, optional");
    private readonly ComboBox watchType = Ui.Pick(Values.Names, 2);
    private readonly Table<Watch> watches = new(("Label", 0, w => w.Label.Length > 0 ? w.Label : Ui.Hex(w.Address)), ("Value", 110, w => w.Value),
        ("Type", 78, w => Values.Types[w.Type].Text), ("Frozen", 62, w => w.Frozen != null ? "Yes" : ""));

    private readonly TextBox pattern, module = Ui.Box("Module, or all memory");
    private readonly TextBlock patternText = Ui.Text("Bytes with ?? for any byte.");
    private readonly Table<object> matches = new(("Address", 0, a => Ui.Hex((ulong)a)));

    private readonly TextBox referenced;
    private readonly TextBlock referenceText = Ui.Text("Code and pointers that refer to an address.");
    private readonly Table<CrossReference> references = new(("Address", 0, r => Ui.Hex(r.Address)), ("Kind", 90, r => r.Kind), ("Bytes", 150, r => Ui.Hex(r.Bytes)));

    private readonly TextBox size = Ui.Box("Size, 0x1000", "0x1000", true), rangeStart = Ui.Box("Address", mono: true), rangeSize = Ui.Box("Size", mono: true);
    private readonly CheckBox reading = new() { Content = "Read", IsChecked = true }, writing = new() { Content = "Write", IsChecked = true }, running = new() { Content = "Execute" };
    private readonly Table<MemoryAllocation> allocations = new(("Address", 0, a => Ui.Hex(a.Address)), ("Size", 84, a => Shell.Size(a.Length)),
        ("Access", 66, a => Ui.Access(a.Protection)), ("PID", 58, a => a.Pid.ToString()));

    private static Session Session => Session.Current;
    private static Library Api => Session.Current.Api;

    public MemoryPage()
    {
        editor = new HexEditor((address, length) => Api.ReadMemoryPartial(address, (uint)length, process.Target),
            (address, bytes) => Api.WriteMemory(address, bytes, process.Target));

        scanValue = Ui.Box("Value", enter: () => Shell.Run(next!.IsEnabled ? next : first!, next!.IsEnabled ? Next : First, "Could not scan"));
        scanSecond = Ui.Box("And");
        scanSecond.Visibility = Visibility.Collapsed;
        first = Ui.Button("First scan", First, "Could not scan", "Primary");
        next = Ui.Button("Next scan", Next, "Could not scan");
        cancel = Ui.Button("Cancel", () => Api.CancelScan(), "Could not cancel");
        next.IsEnabled = cancel.IsEnabled = false;
        compare.SelectionChanged += (_, _) => Fit();

        pattern = Ui.Box("48 8B ?? 05", mono: true, enter: () => _ = Shell.Try(FindBytes, "Could not search"));
        referenced = Ui.Box("0x...", mono: true, enter: () => _ = Shell.Try(FindReferences, "Could not search"));

        var home = Ui.Button("Go to start", GoHome, "Could not read");
        var dump = Ui.Button("Save ELF", DumpExecutable, "Could not save it");
        var left = Ui.Filled(Ui.Line(process, new TextBlock { TextTrimming = TextTrimming.CharacterEllipsis }, home, dump), editor);

        side.Add("Scan", Scan()).Add("Watch", WatchList()).Add("Bytes", Bytes()).Add("References", References())
            .Add("Allocate", Allocations(), LoadAllocations).Start();
        Content = Ui.Columns((1.35, Ui.Card("", "", left)), (1, Ui.Card("", "", side)));

        Fit();
        process.Chosen += async () => await Shell.Try(GoHome, "Could not read");
        Watches.Current.Changed += () => watches.Fill(Watches.Current.List, (a, b) => a == b);
        watches.Fill(Watches.Current.List);
    }

    public async Task Show()
    {
        bool had = process.HasProcess;
        await process.Load();
        if (!process.HasProcess)
        {
            editor.Clear();
            scanText.Text = "Start a game, or pick a process above.";
        }
        else if (had) await editor.Reload();
    }

    public async Task View(int pid, ulong address)
    {
        if (process.Pid != pid) await process.Load(pid);
        await editor.Go(address);
    }

    private async Task GoHome()
    {
        next.IsEnabled = false;
        results.ItemsSource = null;
        scanText.Text = "";
        if (!process.HasProcess) return;
        await editor.Go((await Api.GetBaseAddress(process.Target)).Base);
    }

    private async Task DumpExecutable()
    {
        var target = process.Target;
        var picker = new SaveFileDialog { FileName = "eboot.elf", Filter = "ELF|*.elf" };
        if (picker.ShowDialog() != true) return;
        await Api.DumpModule(picker.FileName, process: target);
        Shell.Toast("Saved", picker.FileName);
    }

    private UIElement Scan()
    {
        results.Opened += r => _ = Shell.Try(() => editor.Go(r.Address), "Could not read");
        results.Menu("View", r => editor.Go(r.Address), "Could not read");
        results.Menu("Watch", r => { Add(r.Address, scanType.SelectedIndex, ""); return Task.CompletedTask; }, "");
        results.Menu("Set value", async r =>
        {
            var values = await Shell.Prompt("Set value", "At " + Ui.Hex(r.Address), "Set", new Field("Value", r.Value));
            if (values == null) return;
            await Api.WriteMemory(r.Address, Values.Parse(Values.Types[scanType.SelectedIndex].Type, values[0]), process.Target);
            await ShowResults();
        }, "Could not write");
        results.Menu("Copy address", r => { Shell.Copy(Ui.Hex(r.Address), "Address"); return Task.CompletedTask; }, "");
        results.Menu("Find references", r => Refer(r.Address), "Could not search");

        return Ui.Filled(Ui.Stack(Ui.Line(scanType, compare), Ui.Line(scanValue, scanSecond), scanWhere,
            Ui.Wrap(first, next, cancel, Ui.Button("Reset", Reset, "Could not reset")), scanText), results,
            Ui.Button("Refresh values", ShowResults, "Could not read the values"));
    }

    private void Fit()
    {
        var chosen = Compares[compare.SelectedIndex].Compare;
        scanValue.IsEnabled = Needs(chosen);
        scanSecond.Visibility = chosen == ScanCompare.Between ? Visibility.Visible : Visibility.Collapsed;
        ((Grid)scanSecond.Parent).ColumnDefinitions[1].Width = chosen == ScanCompare.Between ? new GridLength(1, GridUnitType.Star) : GridLength.Auto;
    }

    private static bool Needs(ScanCompare compare) => compare <= ScanCompare.Between || compare is ScanCompare.IncreasedBy or ScanCompare.DecreasedBy;

    private (ScanCompare Compare, string? Value, string? Second) Wanted()
    {
        var chosen = Compares[compare.SelectedIndex].Compare;
        string value = scanValue.Text.Trim(), second = scanSecond.Text.Trim();
        if (Needs(chosen) && value.Length == 0) throw new InvalidOperationException("Type the value to look for.");
        if (chosen == ScanCompare.Between && second.Length == 0) throw new InvalidOperationException("Type both ends of the range.");
        return (chosen, Needs(chosen) ? value : null, chosen == ScanCompare.Between ? second : null);
    }

    private Task First()
    {
        var (chosen, value, second) = Wanted();
        if (chosen > ScanCompare.Between && chosen != ScanCompare.Unknown)
            throw new InvalidOperationException("The first scan needs a value, or \"Unknown value\".");
        var range = new ScanRange { Protection = scanWhere.SelectedIndex == 0 ? MemoryProtection.ReadWrite : null };
        return Finish(Api.FirstScan(Values.Types[scanType.SelectedIndex].Type, chosen, value, second, range, process.Target));
    }

    private Task Next()
    {
        var (chosen, value, second) = Wanted();
        return Finish(Api.NextScan(chosen, value, second));
    }

    private async Task Finish(Task<ScanStatus> scan)
    {
        scanText.Text = "Scanning";
        cancel.IsEnabled = true;
        try
        {
            var status = await scan;
            scanText.Text = $"{status.Count:N0} found in {status.TimeMs / 1000.0:0.0} s" + (status.Cancelled ? ", cancelled" : "") +
                            (status.Count > MostResults ? $", the first {MostResults} shown" : "");
            await ShowResults();
            await Dispatcher.InvokeAsync(() => next.IsEnabled = status.Count > 0, DispatcherPriority.Background);
        }
        catch
        {
            scanText.Text = "The scan did not finish.";
            throw;
        }
        finally
        {
            cancel.IsEnabled = false;
        }
    }

    private async Task ShowResults() => results.Fill(await Api.GetScanResults(0, MostResults, live: true), (a, b) => a.Address == b.Address);

    private async Task Reset()
    {
        await Api.ClearScan();
        results.ItemsSource = null;
        next.IsEnabled = false;
        scanText.Text = "";
    }

    private UIElement WatchList()
    {
        watches.Opened += w => Shell.ViewMemory(w.Pid, w.Address);
        watches.Menu("Set value", async w =>
        {
            var values = await Shell.Prompt("Set value", "At " + Ui.Hex(w.Address), "Set", new Field("Value", w.Value));
            if (values != null) await Watches.Current.Set(w, Values.Parse(Values.Types[w.Type].Type, values[0]));
        }, "Could not write");
        watches.Menu("Freeze or unfreeze", Watches.Current.Freeze, "Could not freeze it");
        watches.Menu("View", w => { Shell.ViewMemory(w.Pid, w.Address); return Task.CompletedTask; }, "");
        watches.Menu("Rename", async w =>
        {
            var values = await Shell.Prompt("Rename", "", "Save", new Field("Label", w.Label));
            if (values != null) w.Label = values[0].Trim();
        }, "");
        watches.Menu("What writes to it", w => FindWriters(w), "Could not watch it");
        watches.Menu("Remove", w => { Watches.Current.Remove(w); return Task.CompletedTask; }, "");

        var add = Ui.Button("Watch", () => { Add(Ui.Address(watchAddress.Text), watchType.SelectedIndex, watchLabel.Text.Trim()); return Task.CompletedTask; }, "Could not add it", "Primary");
        return Ui.Filled(Ui.Stack(Ui.Line(watchAddress, watchType), Ui.Line(watchLabel, add),
            Ui.Text("Values refresh by themselves. Frozen ones are written back twice a second while the app is open.")), watches);
    }

    private void Add(ulong address, int type, string label)
    {
        if (!process.HasProcess) throw new InvalidOperationException("Pick a process, or start a game.");
        Watches.Current.Add(new Watch(process.Pid, address, type, label));
        Shell.Toast("Watching", label.Length > 0 ? label : Ui.Hex(address));
    }

    private static async Task FindWriters(Watch watch)
    {
        int length = Math.Min(8, Values.Types[watch.Type].Size);
        if (!await Shell.Ask("Find what writes to it?", "Attaches the debugger to the process for 10 seconds and lists the code that writes there.", "Start")) return;

        var status = await Api.GetDebuggerStatus();
        bool ours = !status.Attached;
        if (!ours && status.PID != watch.Pid) throw new InvalidOperationException("The debugger is attached to another process.");
        if (ours) await Api.AttachDebugger(ProcessTarget.Pid(watch.Pid), listen: false);

        Dictionary<ulong, int> found;
        try
        {
            Shell.Toast("Watching for 10 seconds", "Change the value in the game now.");
            found = await Api.FindWhatWrites(watch.Address, length, TimeSpan.FromSeconds(10));
        }
        finally
        {
            if (ours) await Api.DetachDebugger();
        }

        var table = new Table<object>(("Code address", 0, f => Ui.Hex(((KeyValuePair<ulong, int>)f).Key)), ("Times", 90, f => ((KeyValuePair<ulong, int>)f).Value.ToString()));
        table.Opened += f => { Shell.CloseSheet(); Shell.ViewMemory(watch.Pid, ((KeyValuePair<ulong, int>)f).Key); };
        table.Fill(found.OrderByDescending(f => f.Value).Cast<object>());
        Shell.Sheet(found.Count > 0 ? "Code that writes to " + Ui.Hex(watch.Address) : "Nothing wrote to it", table, 460, 360);
    }

    private UIElement Bytes()
    {
        matches.Opened += a => _ = Shell.Try(() => editor.Go((ulong)a), "Could not read");
        matches.Menu("View", a => editor.Go((ulong)a), "Could not read");
        matches.Menu("Copy address", a => { Shell.Copy(Ui.Hex((ulong)a), "Address"); return Task.CompletedTask; }, "");
        matches.Menu("Find references", a => Refer((ulong)a), "Could not search");
        return Ui.Filled(Ui.Stack(pattern, Ui.Line(module, Ui.Button("Find", FindBytes, "Could not search", "Primary")), patternText), matches);
    }

    private async Task FindBytes()
    {
        string wanted = pattern.Text.Trim(), inside = module.Text.Trim();
        if (wanted.Length == 0) throw new InvalidOperationException("Type the bytes to look for.");
        patternText.Text = "Searching";
        var found = await Api.AobScan(wanted, inside.Length > 0 ? new ScanRange { Module = inside } : null, MostResults, process.Target);
        matches.Fill(found.Addresses.Cast<object>());
        patternText.Text = $"{Shell.Count(found.Addresses.Length, "match")[..^(found.Addresses.Length == 1 ? 0 : 1)]}{(found.Addresses.Length == 1 ? "" : "es")} in {found.TimeMs / 1000.0:0.0} s" +
                           (found.Truncated ? ", there are more" : "");
    }

    private UIElement References()
    {
        references.Opened += r => _ = Shell.Try(() => editor.Go(r.Address), "Could not read");
        references.Menu("View", r => editor.Go(r.Address), "Could not read");
        references.Menu("Copy address", r => { Shell.Copy(Ui.Hex(r.Address), "Address"); return Task.CompletedTask; }, "");
        var picked = Ui.Button("Use picked byte", () => Refer(editor.Selected), "Could not search");
        return Ui.Filled(Ui.Stack(Ui.Line(referenced, Ui.Button("Find", FindReferences, "Could not search", "Primary")), picked, referenceText), references);
    }

    private Task Refer(ulong address)
    {
        referenced.Text = Ui.Hex(address);
        side.Show(3);
        return FindReferences();
    }

    private async Task FindReferences()
    {
        ulong address = Ui.Address(referenced.Text);
        referenceText.Text = "Searching";
        try
        {
            var found = await Api.FindReferences(address, process: process.Target);
            references.Fill(found);
            referenceText.Text = Shell.Count(found.Count, "reference") + " to " + Ui.Hex(address);
        }
        catch
        {
            referenceText.Text = "";
            throw;
        }
    }

    private UIElement Allocations()
    {
        allocations.Opened += a => Shell.ViewMemory(a.Pid, a.Address);
        allocations.Menu("View", a => { Shell.ViewMemory(a.Pid, a.Address); return Task.CompletedTask; }, "");
        allocations.Menu("Copy address", a => { Shell.Copy(Ui.Hex(a.Address), "Address"); return Task.CompletedTask; }, "");
        allocations.Menu("Free", async a =>
        {
            if (!await Shell.Ask($"Free {Ui.Hex(a.Address)}?", "The process crashes if it still uses this memory.", "Free", true)) return;
            await Api.FreeMemory(a.Address, (uint)a.Length, ProcessTarget.Pid(a.Pid));
            await LoadAllocations();
        }, "Could not free it");

        var access = Ui.Wrap(reading, writing, running);
        foreach (CheckBox box in access.Children) box.Margin = new Thickness(0, 0, 14, 0);
        return Ui.Filled(Ui.Stack(access, Ui.Line(size, Ui.Button("Allocate", Allocate, "Could not allocate", "Primary")),
            Ui.Line(rangeStart, rangeSize, Ui.Button("Set access", Protect, "Could not change it")),
            Ui.Text("Memory Nexus has allocated:")), allocations, Ui.Button("Reload", LoadAllocations, "Could not list it"));
    }

    private MemoryProtection Chosen => (reading.IsChecked == true ? MemoryProtection.Read : 0) | (writing.IsChecked == true ? MemoryProtection.Write : 0) |
                                       (running.IsChecked == true ? MemoryProtection.Execute : 0);

    private static uint Size(string text) => (uint)(text.Trim().StartsWith("0x", StringComparison.OrdinalIgnoreCase) ? Ui.Address(text)
        : uint.TryParse(text.Trim(), out uint plain) ? plain : throw new InvalidOperationException("The size is a number, such as 4096 or 0x1000."));

    private async Task Allocate()
    {
        ulong at = await Api.AllocateMemory(Size(size.Text), Chosen, process.Target);
        await LoadAllocations();
        await editor.Go(at);
        Shell.Toast("Allocated", "At " + Ui.Hex(at));
    }

    private async Task Protect()
    {
        await Api.SetMemoryProtection(Ui.Address(rangeStart.Text), Size(rangeSize.Text), Chosen, process.Target);
        Shell.Toast("Access changed", $"{rangeStart.Text.Trim()} is now {Ui.Access(Chosen)}");
    }

    private async Task LoadAllocations() => allocations.Fill(await Api.GetAllocations(), (a, b) => a.Address == b.Address);
}
