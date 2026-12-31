using System.Globalization;
using System.Windows;
using System.Windows.Controls;
using Microsoft.Win32;
using NexusFramework;
using static NexusFramework.Definitions;

namespace ConsoleManager.Pages;

public sealed class ProcessesPage : UserControl, IPage
{
    private const string PluginFolder = "/data/NexusFramework/plugins/";

    private readonly TextBlock count = Ui.Text("", "Heading"), name = Ui.Text("", "Title"), about = Ui.Text("");
    private readonly TextBox filter = Ui.Box("Filter");
    private readonly Table<ProcessList> processes = new(("Name", 0, p => p.Exec), ("PID", 56, p => p.PID.ToString()), ("Title ID", 92, p => p.TitleId),
        ("Memory", 78, p => Shell.Size(p.ResidentPages * 0x4000)));
    private readonly StackPanel nothing = new() { VerticalAlignment = VerticalAlignment.Center };
    private readonly DockPanel detail = new() { Visibility = Visibility.Collapsed };
    private readonly Sections sections = new();

    private readonly Table<ModuleEntry> modules = new(("Module", 0, m => m.LoadedByNexus ? m.Name + "  (loaded by Nexus)" : m.Name), ("Base", 126, m => Ui.Hex(m.Base)), ("Handle", 66, m => $"0x{m.Handle:X}"));
    private readonly Table<ThreadInfo> threads = new(("Thread", 0, t => t.Name.Length > 0 ? t.Name : "Unnamed"), ("ID", 74, t => t.Id.ToString()), ("State", 82, t => t.State),
        ("Priority", 64, t => t.Priority.ToString()), ("CPU", 46, t => t.LastCpu.ToString()), ("Run time", 84, t => Span(t.RuntimeMicroseconds)));
    private readonly Table<MemoryEntry> maps = new(("Name", 0, m => m.Name.Length > 0 ? m.Name : "–"), ("Start", 118, m => Ui.Hex(m.Start)), ("Size", 80, m => Shell.Size(m.End - m.Start)),
        ("Access", 66, m => Ui.Access((MemoryProtection)m.Protection)));
    private readonly TextBox mapFilter = Ui.Box("Filter by name");
    private readonly StackPanel facts = new();
    private readonly TextBox modulePath = Ui.Box(PluginFolder + "plugin.sprx", mono: true), moduleArguments = Ui.Box("Arguments, optional");
    private readonly TextBox symbolModule = Ui.Box("libkernel.sprx", "libkernel.sprx"), symbolName = Ui.Box("sceKernelUsleep"), symbolAddress = Ui.Box("Address", mono: true);
    private readonly TextBox callAddress = Ui.Box("Address", mono: true), callArguments = Ui.Box("Arguments: 1, 0x20, 1.5f, \"text\"");
    private readonly Table<Injected> injected = new(("Loaded code", 0, i => i.Name), ("Base", 126, i => Ui.Hex(i.Base)), ("Size", 78, i => Shell.Size(i.Size)));
    private readonly List<(int Pid, LoadedELF Elf, string Name)> elves = [];

    private sealed record Injected(string Name, ulong Base, ulong Size, Func<Task> Remove);

    private List<ProcessList> all = [];
    private MemoryEntry[] mapped = [];
    private ProcessList? picked;
    private bool filling;

    private static Library Api => Session.Current.Api;
    private ProcessTarget Target => ProcessTarget.Pid(picked!.PID);

    public ProcessesPage()
    {
        filter.Width = 150;
        filter.TextChanged += (_, _) => Draw();
        mapFilter.TextChanged += (_, _) => DrawMaps();
        processes.SelectionChanged += async (_, _) =>
        {
            if (!filling && processes.Picked is { } process) await Shell.Try(() => Pick(process), "Could not read the process");
        };

        processes.Menu("View memory", _ => OpenMemory(), "");
        processes.Menu("Load plugin", _ => LoadPlugin(), "Could not load the plugin");
        processes.Menu("Copy PID", p => { Shell.Copy(p.PID.ToString(), "PID"); return Task.CompletedTask; }, "");
        processes.Menu("End", _ => End(), "Could not end it");

        nothing.Children.Add(Ui.Text("\uE950", "Glyph"));
        nothing.Children.Add(new TextBlock { Text = "Pick a process to look inside it", Style = Ui.Style("Quiet"), TextAlignment = TextAlignment.Center, Margin = new Thickness(0, 10, 0, 0) });
        ((TextBlock)nothing.Children[0]).FontSize = 30;

        var actions = Ui.Wrap(Ui.Button("Load plugin", LoadPlugin, "Could not load the plugin", "Primary"), Ui.Button("Memory", OpenMemory, ""),
            Ui.Button("Suspend", Suspend, "Could not suspend it"), Ui.Button("Resume", Resume, "Could not resume it"), Ui.Button("End", End, "Could not end it", "Dangerous"));
        actions.Margin = new Thickness(0, 12, 0, 0);
        var head = Ui.Stack(name, actions);
        head.Children.Insert(1, about);

        BuildModules();
        maps.Opened += m => Shell.ViewMemory(picked!.PID, m.Start);
        maps.Menu("View memory", m => { Shell.ViewMemory(picked!.PID, m.Start); return Task.CompletedTask; }, "");
        maps.Menu("Copy start", m => { Shell.Copy(Ui.Hex(m.Start), "Address"); return Task.CompletedTask; }, "");

        sections.Add("Modules", modules, LoadModules).Add("Threads", threads, LoadThreads).Add("Memory map", Ui.Filled(mapFilter, maps), LoadMaps)
            .Add("Details", Ui.Scroll(facts), LoadDetails).Add("Code", Code(), LoadInjected);
        var filled = Ui.Filled(head, sections);
        detail.Children.Add(filled);

        var top = Ui.Line(count, filter, Ui.Icon("\uE72C", "Reload", Load, "Could not list the processes"));
        count.TextTrimming = TextTrimming.CharacterEllipsis;
        var right = new Grid();
        right.Children.Add(nothing);
        right.Children.Add(detail);
        top.ColumnDefinitions[0].Width = new GridLength(1, GridUnitType.Star);
        Content = Ui.Columns((1, Ui.Card("", "", Ui.Filled(top, processes))), (1.15, Ui.Card("", "", right)));
    }

    private static string Span(ulong microseconds)
    {
        var time = TimeSpan.FromMicroseconds(microseconds);
        return time.TotalHours >= 1 ? $"{(int)time.TotalHours}h {time.Minutes}m" : time.TotalMinutes >= 1 ? $"{time.Minutes}m {time.Seconds}s" : $"{time.TotalSeconds:0.0}s";
    }

    public Task Show() => Load();

    private async Task Load()
    {
        await Api.GetProcessList();
        all = Api.ProcessList.OrderByDescending(p => p.PID).ToList();
        Draw();

        if (picked != null && all.All(p => p.PID != picked.PID)) await Pick(null);
        else if (picked == null && all.FirstOrDefault(p => p.PID == Session.Current.AppPid && Session.Current.GameRunning) is { } game)
        {
            Draw(game.PID);
            await Pick(game);
        }
    }

    private void Draw(int select = 0)
    {
        string wanted = filter.Text.Trim();
        var shown = all.Where(p => p.Exec.Contains(wanted, StringComparison.OrdinalIgnoreCase) || p.PID.ToString() == wanted ||
                                   p.TitleId.Contains(wanted, StringComparison.OrdinalIgnoreCase)).ToList();
        filling = true;
        processes.Fill(shown, (a, b) => a.PID == b.PID);
        if (select > 0) processes.SelectedIndex = shown.FindIndex(p => p.PID == select);
        filling = false;
        count.Text = shown.Count == 1 ? "1 process" : $"{shown.Count} processes";
    }

    private async Task Pick(ProcessList? process)
    {
        picked = process;
        nothing.Visibility = process == null ? Visibility.Visible : Visibility.Collapsed;
        detail.Visibility = process == null ? Visibility.Collapsed : Visibility.Visible;
        modules.ItemsSource = threads.ItemsSource = maps.ItemsSource = null;
        facts.Children.Clear();
        if (process == null) return;

        name.Text = process.Exec;
        about.Text = $"PID {process.PID}   ·   {process.State}" + (process.TitleId.Length > 0 ? "   ·   " + process.TitleId : "");
        bool home = ProcessPicker.IsHome(process);
        sections.Visibility = home ? Visibility.Collapsed : Visibility.Visible;
        if (home) about.Text += "   ·   the home screen is left alone here";
        else if (sections.Selected < 0) sections.Show(0);
        else await sections.Reload();
    }

    private bool HomeScreen()
    {
        if (!ProcessPicker.IsHome(picked!)) return false;
        Shell.Toast("Not on the home screen", "Touching this process can lock up the console.", Tone.Warn);
        return true;
    }

    private async Task LoadModules()
    {
        int pid = picked!.PID;
        var list = await Api.GetModules(Target);
        if (picked?.PID == pid) modules.Fill(list.OrderByDescending(m => m.LoadedByNexus), (a, b) => a.Handle == b.Handle);
    }

    private async Task LoadThreads()
    {
        int pid = picked!.PID;
        var list = await Api.GetProcessThreads(Target);
        if (picked?.PID == pid) threads.Fill(list, (a, b) => a.Id == b.Id);
    }

    private async Task LoadMaps()
    {
        int pid = picked!.PID;
        var list = await Api.GetVirtualMemoryMaps(Target) ?? [];
        if (picked?.PID != pid) return;
        mapped = list;
        DrawMaps();
    }

    private void DrawMaps() => maps.Fill(mapped.Where(m => m.Name.Contains(mapFilter.Text.Trim(), StringComparison.OrdinalIgnoreCase)), (a, b) => a.Start == b.Start);

    private async Task LoadDetails()
    {
        int pid = picked!.PID;
        var p = await Api.GetProcessDetails(Target);
        if (picked?.PID != pid) return;

        facts.Children.Clear();
        void Fact(string label, string value)
        {
            if (value.Length == 0) return;
            var line = new DockPanel { Margin = new Thickness(0, 0, 0, 9) };
            line.Children.Add(new TextBlock { Text = label, Style = Ui.Style("Quiet"), Width = 120 });
            line.Children.Add(new TextBlock { Text = value, TextWrapping = TextWrapping.Wrap });
            facts.Children.Add(line);
        }

        Fact("Name", p.Name);
        Fact("Executable", p.ExecutableName);
        Fact("Path", p.Path);
        Fact("Title ID", p.TitleId);
        Fact("Content ID", p.ContentId);
        Fact("App ID", p.AppId > 0 ? $"0x{p.AppId:X}" : "");
        Fact("Parent", p.ParentPID.ToString());
        Fact("User ID", p.UserId.ToString());
        Fact("Auth ID", $"0x{p.AuthId:X16}");
        Fact("Flags", Ui.Hex(p.Flags));
        Fact("Started", p.StartTime.Year > 1970 ? p.StartTime.LocalDateTime.ToString("g") : "");
        Fact("Processor time", Span(p.RuntimeMicroseconds));
        Fact("Threads", p.Threads.ToString());
        Fact("Base address", Ui.Hex(p.BaseAddress));
        Fact("Modules", p.ModuleCount.ToString());
        Fact("Mapped memory", $"{Shell.Size(p.MappedBytes)} in {Shell.Count(p.MapCount, "range")}");
        Fact("In use", Shell.Size(p.ResidentPages * 0x4000));
        Fact("Debugger", p.Debugged ? "Attached" : "Not attached");
    }

    private void BuildModules()
    {
        modules.Opened += m => Shell.ViewMemory(picked!.PID, m.Base);
        modules.Menu("View memory", m => { Shell.ViewMemory(picked!.PID, m.Base); return Task.CompletedTask; }, "");
        modules.Menu("Save as ELF", async m =>
        {
            var picker = new SaveFileDialog { FileName = System.IO.Path.ChangeExtension(m.Name, ".elf") };
            if (picker.ShowDialog() != true) return;
            await Api.DumpModule(picker.FileName, m.Name, Target);
            Shell.Toast("Saved", picker.FileName);
        }, "Could not save the module");
        modules.Menu("Find a function", m => { symbolModule.Text = m.Name; sections.Show(4); symbolName.Focus(); return Task.CompletedTask; }, "");
        modules.Menu("Copy base address", m => { Shell.Copy(Ui.Hex(m.Base), "Address"); return Task.CompletedTask; }, "");
        modules.Menu("Copy path", m => { Shell.Copy(m.Path.Length > 0 ? m.Path : m.Name, "Path"); return Task.CompletedTask; }, "");
        var unload = modules.Menu("Unload", Unload, "Could not unload the plugin");
        modules.Opening += m => unload.Visibility = m.LoadedByNexus ? Visibility.Visible : Visibility.Collapsed;
    }

    private async Task Unload(ModuleEntry module)
    {
        if (!await Shell.Ask($"Unload {module.Name}?", "The game crashes if the plugin left hooks or threads behind.", "Unload", true)) return;
        await Api.UnloadModule(module, Target);
        await LoadModules();
    }

    private Task OpenMemory()
    {
        if (!HomeScreen()) _ = Shell.Try(async () => Shell.ViewMemory(picked!.PID, (await Api.GetBaseAddress(Target)).Base), "Could not read");
        return Task.CompletedTask;
    }

    private async Task LoadPlugin()
    {
        if (HomeScreen()) return;
        var picker = new OpenFileDialog { Filter = "Plugins|*.sprx;*.prx" };
        if (picker.ShowDialog() == true) await Loaded(await Api.LoadModuleFromFile(picker.FileName, Target));
    }

    private new async Task Loaded(LoadedModule? module)
    {
        Shell.Toast(module?.AlreadyLoaded == true ? "Already loaded" : "Plugin loaded", module?.Name ?? "");
        await LoadModules();
    }

    private async Task Suspend()
    {
        if (HomeScreen()) return;
        await Api.SuspendProcess(Target);
        Shell.Toast("Suspended", picked!.Exec);
    }

    private async Task Resume()
    {
        if (HomeScreen()) return;
        await Api.ResumeProcess(Target);
        Shell.Toast("Resumed", picked!.Exec);
    }

    private async Task End()
    {
        if (HomeScreen() || !await Shell.Ask($"End {picked!.Exec}?", $"PID {picked.PID}. Ending a system process can lock up the console.", "End process", true)) return;
        await Api.KillProcess(Target);
        await Load();
    }

    private UIElement Code()
    {
        injected.Menu("View memory", i => { Shell.ViewMemory(picked!.PID, i.Base); return Task.CompletedTask; }, "");
        injected.Menu("Remove", async i =>
        {
            if (!await Shell.Ask($"Remove {i.Name}?", "The process crashes if it is still running this code.", "Remove", true)) return;
            await i.Remove();
            await LoadInjected();
        }, "Could not remove it");

        var plugin = Ui.Labelled("Load a plugin that is on the console", Ui.Stack(modulePath,
            Ui.Line(moduleArguments, Ui.Button("Load", LoadConsolePlugin, "Could not load the plugin", "Primary"))));
        var symbol = Ui.Labelled("Find a function in a module", Ui.Stack(Ui.Line(symbolModule, symbolName),
            Ui.Line(symbolAddress, Ui.Button("Find", FindSymbol, "Could not find it"))));
        var call = Ui.Labelled("Call a function", Ui.Stack(Ui.Line(callAddress, callArguments, Ui.Button("Call", Call, "The call failed"))));
        var load = Ui.Wrap(Ui.Button("Load ELF", LoadElf, "Could not load the ELF"), Ui.Button("Install hooks", InstallHooks, "Could not install the hooks"),
            Ui.Button("Reload list", LoadInjected, "Could not list the code"));
        injected.Height = 150;
        return Ui.Scroll(Ui.Stack(plugin, symbol, call, load, injected));
    }

    private async Task LoadConsolePlugin()
    {
        string path = modulePath.Text.Trim(), arguments = moduleArguments.Text.Trim();
        if (path.Length == 0) throw new InvalidOperationException("Give the plugin's path on the console.");
        var module = arguments.Length > 0 ? await Api.LoadModule(path, arguments, Target) : await Api.LoadModule(path, Target);
        await Loaded(module);
    }

    private async Task FindSymbol()
    {
        int handle = await Api.GetModuleHandle(symbolModule.Text.Trim(), Target);
        ulong address = await Api.ResolveSymbol(handle, symbolName.Text.Trim(), Target);
        symbolAddress.Text = callAddress.Text = Ui.Hex(address);
    }

    private static object Argument(string text)
    {
        var culture = CultureInfo.InvariantCulture;
        if (text.Length > 1 && text[0] == '"' && text[^1] == '"') return text[1..^1];
        if (text.StartsWith("0x", StringComparison.OrdinalIgnoreCase)) return Ui.Address(text);
        if (long.TryParse(text, NumberStyles.AllowLeadingSign, culture, out long whole)) return whole;
        if (text.EndsWith('f') && float.TryParse(text[..^1], NumberStyles.Float, culture, out float single)) return single;
        if (double.TryParse(text, NumberStyles.Float, culture, out double real)) return real;
        throw new InvalidOperationException($"\"{text}\" is not a number, or text in quotes.");
    }

    private async Task Call()
    {
        ulong address = Ui.Address(callAddress.Text);
        object?[] arguments = System.Text.RegularExpressions.Regex.Matches(callArguments.Text, "\"[^\"]*\"|[^,\\s]+").Select(m => (object?)Argument(m.Value)).ToArray();
        if (!await Shell.Ask("Call " + Ui.Hex(address) + "?", "A wrong address or argument crashes the process.", "Call", true)) return;
        ulong result = await Api.RemoteCallMethod(Target, address, false, arguments);
        Shell.Toast("Returned " + Ui.Hex(result), result.ToString());
    }

    private async Task LoadElf()
    {
        var picker = new OpenFileDialog { Filter = "ELF files|*.elf;*.o;*.bin|All files|*.*" };
        if (picker.ShowDialog() != true) return;
        string file = System.IO.Path.GetFileName(picker.FileName), path = PluginFolder + file;
        await Api.UploadFile(picker.FileName, path);
        if (await Api.LoadELF(path, Target) is { } elf) elves.Add((picked!.PID, elf, file));
        await LoadInjected();
        Shell.Toast("ELF loaded", file);
    }

    private async Task InstallHooks()
    {
        var picker = new OpenFileDialog { Filter = "Hook blobs|*.bin|All files|*.*" };
        if (picker.ShowDialog() != true) return;
        var hooks = await Api.InstallHooks(picker.FileName, Target);
        await LoadInjected();
        int placed = hooks.Hooks.Count(h => h.Placed);
        Shell.Toast("Hooks installed", $"{placed} of {hooks.Hooks.Count} placed", placed == hooks.Hooks.Count ? Tone.Ok : Tone.Warn);
    }

    private async Task LoadInjected()
    {
        var target = Target;
        int pid = picked!.PID;
        var hooks = await Api.GetHooks(target);
        if (picked?.PID != pid) return;
        injected.Fill(hooks.Blobs.Select(b => new Injected($"{b.Name}, {Shell.Count(b.Hooks.Count, "hook")}", b.Base, b.Size, () => Api.UninstallHooks(b.Base, target)))
            .Concat(elves.Where(e => e.Pid == pid).Select(e => new Injected(e.Name, e.Elf.Base, (ulong)e.Elf.Size, async () =>
            {
                await Api.UnloadELF(e.Elf, target);
                elves.RemoveAll(x => x.Elf == e.Elf);
            }))), (a, b) => a.Base == b.Base);
    }
}
