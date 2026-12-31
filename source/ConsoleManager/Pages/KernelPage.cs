using System.Windows;
using System.Windows.Controls;
using Microsoft.Win32;
using NexusFramework;
using static NexusFramework.Definitions;

namespace ConsoleManager.Pages;

public sealed class KernelPage : UserControl, IPage
{
    private readonly HexEditor editor;
    private readonly HexEditor physical;
    private readonly TextBlock layoutText = Ui.Text(""), found = Ui.Text("Kernel data is searched unless you give a start and size.");
    private readonly Table<KernelMapping> maps = new(("Name", 0, m => m.Name), ("Start", 146, m => Ui.Hex(m.Start)), ("Size", 68, m => Shell.Size(m.End - m.Start)),
        ("Access", 60, m => Ui.Access(m.Protection)));
    private readonly Table<object> matches = new(("Address", 0, a => Ui.Hex((ulong)a)));
    private readonly TextBox pattern, from = Ui.Box("Start", mono: true), length = Ui.Box("Size", mono: true);
    private readonly TextBox register, value = Ui.Box("Value", mono: true);
    private readonly Button dump, dumpThere;
    private readonly Sections left;
    private KernelLayout? layout;

    private static Library Api => Session.Current.Api;

    public KernelPage()
    {
        editor = new HexEditor((address, size) => Api.ReadKernelMemory<byte[]>(address, (uint)size), (address, bytes) => Api.WriteKernelMemory(address, bytes))
        {
            Confirm = count => Shell.Ask($"Write {Shell.Count(count, "byte")} to the kernel?", "A bad write crashes the console right away.", "Write", true)
        };
        physical = new HexEditor((address, size) => Api.ReadPhysicalMemory<byte[]>(address, (uint)size), (address, bytes) => Api.WritePhysicalMemory(address, bytes))
        {
            Confirm = count => Shell.Ask($"Write {Shell.Count(count, "byte")} to physical memory?", "A bad write crashes the console right away.", "Write", true)
        };

        pattern = Ui.Box("48 8B ?? 05", mono: true, enter: () => _ = Shell.Try(Find, "Could not search"));
        register = Ui.Box("0xC0000082", "0xC0000082", true, () => _ = Shell.Try(ReadRegister, "Could not read it"));
        value.IsReadOnly = true;
        dump = Ui.Button("Save kernel", Dump, "Could not save the kernel");
        dumpThere = Ui.Button("Save on console", DumpThere, "Could not save the kernel");

        maps.Opened += m => _ = Shell.Try(() => Look(m.Start), "Could not read");
        maps.Menu("View", m => Look(m.Start), "Could not read");
        maps.Menu("View its physical memory", m => { left!.Show(1); return physical.Go(m.PhysicalAddress); }, "Could not read");
        maps.Menu("Copy start", m => { Shell.Copy(Ui.Hex(m.Start), "Address"); return Task.CompletedTask; }, "");
        matches.Opened += a => _ = Shell.Try(() => Look((ulong)a), "Could not read");
        matches.Menu("View", a => Look((ulong)a), "Could not read");
        matches.Menu("Copy address", a => { Shell.Copy(Ui.Hex((ulong)a), "Address"); return Task.CompletedTask; }, "");

        var physicalNote = Ui.Text("Type a physical address and read it. Reading an address with no memory behind it can crash the console.");
        left = new Sections().Add("Kernel memory", Ui.Filled(layoutText, editor)).Add("Physical memory", Ui.Filled(physicalNote, physical)).Start();
        var right = new Sections()
            .Add("Find bytes", Ui.Filled(Ui.Stack(pattern, Ui.Line(from, length, Ui.Button("Find", Find, "Could not search", "Primary")), found), matches))
            .Add("Memory map", Ui.Filled(Ui.Button("Load the map", LoadMaps, "Could not read the map"), maps))
            .Add("Registers", Ui.Stack(Ui.Labelled("Processor register (MSR)", Ui.Line(register, Ui.Button("Read", ReadRegister, "Could not read it", "Primary"))), value)).Start();
        Content = Ui.Columns((1.25, Ui.Card("Kernel", "", left, dump, dumpThere)), (1, Ui.Card("", "", right)));
    }

    private Task Look(ulong address)
    {
        left.Show(0);
        return editor.Go(address);
    }

    public async Task Show()
    {
        if (layout != null) return;
        layout = await Api.GetKernelLayout();
        bool ps5 = layout.Data != 0, open = !ps5 || layout.CodeOpen;
        dump.Visibility = dumpThere.Visibility = open ? Visibility.Visible : Visibility.Collapsed;
        layoutText.Text = (ps5 ? $"Code {Ui.Hex(layout.Text)}, data {Ui.Hex(layout.Data)}." : $"Starts at {Ui.Hex(layout.Text)}.") +
                          (layout.Dmap != 0 ? $" Physical memory shows at {Ui.Hex(layout.Dmap)}." : "") +
                          (open ? " Reading an address that is not mapped can crash the console." : " The kernel's code cannot be read on this console, its data can.");
        await editor.Go(ps5 ? layout.Data : layout.Text);
    }

    private async Task Find()
    {
        string wanted = pattern.Text.Trim();
        if (wanted.Length == 0) throw new InvalidOperationException("Type the bytes to look for.");
        found.Text = "Searching";
        try
        {
            var result = await Api.FindKernelMemory(wanted, from.Text.Trim().Length > 0 ? Ui.Address(from.Text) : null, length.Text.Trim().Length > 0 ? Ui.Address(length.Text) : null);
            matches.Fill(result.Results.Cast<object>());
            found.Text = $"{result.Results.Count:N0} found in {Shell.Size(result.Scanned)}" + (result.Truncated ? ", there are more" : "");
        }
        catch
        {
            found.Text = "";
            throw;
        }
    }

    private async Task LoadMaps() => maps.Fill(await Api.GetKernelMaps());

    private async Task ReadRegister() => value.Text = Ui.Hex(await Api.ReadMSR((uint)Ui.Address(register.Text)));

    private async Task Dump()
    {
        var picker = new SaveFileDialog { FileName = "kernel.elf" };
        if (picker.ShowDialog() != true) return;
        Shell.Toast("Kernel saved", await Api.DumpKernel(picker.FileName));
    }

    private async Task DumpThere()
    {
        if (!await Shell.Ask("Save the kernel on the console?", "It is written to /data/NexusFramework.", "Save")) return;
        await Api.DumpKernel();
        Shell.Toast("Kernel saved", "In /data/NexusFramework");
    }
}
