using System.IO;
using System.Net.Http;
using System.Windows;
using System.Windows.Controls;
using Microsoft.Win32;
using NexusFramework;
using static NexusFramework.Definitions;

namespace ConsoleManager.Pages;

public sealed class CheatsPage : UserControl, IPage
{
    private const string Folder = "/data/GoldHEN/cheats/";
    private const string Repository = "https://raw.githubusercontent.com/GoldHEN/GoldHEN_Cheat_Repository/main/";

    private static readonly HttpClient Web = new() { Timeout = TimeSpan.FromSeconds(20) };
    private static List<Source>? online;

    private sealed record Source(string File, string Kind, string Where, string? Path = null, string? Text = null)
    {
        public override string ToString() => $"{File}  ·  {Where}";
    }

    private sealed class Cheat(CheatMod mod)
    {
        public CheatMod Mod => mod;
        public CheatState? State { get; set; }

        public string Shown => State switch
        {
            CheatState.On => "On", CheatState.Off => mod.IsButton ? "Not applied" : "Off", CheatState.Mismatch => "Does not match", _ => "…"
        };
    }

    private readonly ComboBox sources = new();
    private readonly TextBlock title = Ui.Text("", "Heading"), about = Ui.Text(""), warning = Ui.Text("");
    private readonly Table<Cheat> table = new(("Cheat", 0, c => c.Mod.Name), ("State", 130, c => c.Shown), ("Kind", 80, c => c.Mod.IsButton ? "Button" : "Switch"));
    private readonly Button save, toggle;
    private readonly DockPanel main;
    private readonly StackPanel nothing = new() { VerticalAlignment = VerticalAlignment.Center };
    private readonly TextBlock nothingText = Ui.Text("");

    private List<Source> found = [];
    private List<Cheat> cheats = [];
    private Source? current;
    private string text = "";
    private int pid;
    private bool filling;

    private static Session Session => Session.Current;
    private static Library Api => Session.Current.Api;
    private ProcessTarget Game => ProcessTarget.Pid(pid);

    public CheatsPage()
    {
        save = Ui.Button("Save to console", Save, "Could not save it");
        save.ToolTip = "Copy it into GoldHEN's cheats folder";
        toggle = Ui.Button("Turn on", Toggle, "Could not change it", "Primary");
        toggle.IsEnabled = false;
        toggle.MinWidth = 96;
        warning.SetResourceReference(TextBlock.ForegroundProperty, "Warn");

        sources.SelectionChanged += async (_, _) =>
        {
            if (!filling && sources.SelectedItem is Source source) await Shell.Try(() => Open(source), "Could not read the cheats");
        };
        table.SelectionChanged += (_, _) => Offer();
        table.Opened += _ => Shell.Run(toggle, Toggle, "Could not change it");
        table.Menu("Compare the bytes", Compare, "Could not compare");

        nothing.Children.Add(Ui.Text("\uE7FC", "Glyph"));
        ((TextBlock)nothing.Children[0]).FontSize = 32;
        nothingText.TextAlignment = TextAlignment.Center;
        nothingText.Margin = new Thickness(0, 12, 0, 0);
        nothing.Children.Add(nothingText);

        var top = Ui.Stack(Ui.Line(sources, Ui.Button("Open file", PickFile, "Could not read the file"), save), title);
        title.Margin = new Thickness(0, 14, 0, 0);
        top.Children.Add(about);
        top.Children.Add(warning);
        var bottom = Ui.Line(toggle, new TextBlock { TextTrimming = TextTrimming.CharacterEllipsis }, Ui.Button("Turn all off", AllOff, "Could not turn them off"),
            Ui.Button("Refresh", Refresh, "Could not read the game"));
        main = Ui.Filled(top, table, bottom);

        var grid = new Grid();
        grid.Children.Add(main);
        grid.Children.Add(nothing);
        Content = Ui.Card("", "", grid);
    }

    public async Task Show()
    {
        if (!Session.GameRunning)
        {
            pid = 0;
            Tell("Start a game to see its cheats");
            return;
        }
        if (pid == Session.AppPid)
        {
            await Refresh();
            return;
        }

        pid = Session.AppPid;
        Tell($"Looking for {Session.AppName} cheats");
        await Find();
    }

    private void Tell(string message)
    {
        nothingText.Text = message;
        nothing.Visibility = message.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
        main.Visibility = message.Length > 0 && cheats.Count == 0 && found.Count == 0 || pid == 0 ? Visibility.Collapsed : Visibility.Visible;
        if (main.Visibility == Visibility.Visible) nothing.Visibility = Visibility.Collapsed;
    }

    private async Task Find()
    {
        string id = Session.AppId;
        cheats = [];
        found = [];

        foreach (string kind in new[] { "json", "shn" })
        {
            try
            {
                found.AddRange((await Api.ListDirectory(Folder + kind)).Where(f => !f.IsDirectory && f.Name.StartsWith(id + "_", StringComparison.OrdinalIgnoreCase))
                    .Select(f => new Source(f.Name, kind, "on the console", f.Path)));
            }
            catch (NexusApiException)
            {
            }
        }

        try
        {
            online ??= [.. await Index("json"), .. await Index("shn")];
            found.AddRange(online.Where(o => o.File.StartsWith(id + "_", StringComparison.OrdinalIgnoreCase) && found.All(f => f.File != o.File)));
        }
        catch (Exception ex) when (ex is HttpRequestException or OperationCanceledException)
        {
            Shell.Toast("GoldHEN's repository is out of reach", "Showing the cheats on the console only.", Tone.Warn);
        }

        string version = Version;
        found = found.OrderByDescending(f => version.Length > 0 && f.File.Contains("_" + version)).ThenByDescending(f => f.Path != null).ToList();
        Offer(0);
        if (found.Count > 0) await Open(found[0]);
        else Tell($"No cheats found for {Session.AppName} ({id}).\nOpen a .json or .shn file from this PC instead.");
        if (found.Count == 0) main.Visibility = Visibility.Visible;
    }

    private static async Task<List<Source>> Index(string kind)
        => (await Web.GetStringAsync(Repository + kind + ".txt")).Split('\n', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries)
            .Select(line => new Source(line.Split('=')[0], kind, "GoldHEN repository")).ToList();

    private static string Version => Session.Api.Process.Version > 0
        ? Session.Api.Process.Version.ToString("00.00", System.Globalization.CultureInfo.InvariantCulture)
        : "";

    private void Offer(int index)
    {
        filling = true;
        sources.ItemsSource = found;
        sources.SelectedIndex = found.Count > 0 ? index : -1;
        filling = false;
    }

    private async Task Open(Source source)
    {
        text = source.Text ?? (source.Path != null
            ? System.Text.Encoding.UTF8.GetString(await Api.ReadFile(source.Path))
            : await Web.GetStringAsync(Repository + source.Kind + "/" + Uri.EscapeDataString(source.File)));
        var file = Library.ParseCheatFile(source.File, text);
        current = source;
        cheats = file.Mods.Select(m => new Cheat(m)).ToList();

        title.Text = file.Name.Length > 0 ? file.Name : source.File;
        about.Text = $"For version {(file.Version.Length > 0 ? file.Version : "unknown")}" + (file.Credits.Count > 0 ? "   ·   by " + string.Join(", ", file.Credits) : "");
        string running = Version;
        bool other = running.Length > 0 && file.Version.Length > 0 && file.Version.TrimStart('0') != running.TrimStart('0');
        warning.Text = other ? $"The game runs version {running}. Cheats that show \"Does not match\" would patch the wrong code." : "";
        warning.Visibility = other ? Visibility.Visible : Visibility.Collapsed;
        save.Visibility = source.Path == null ? Visibility.Visible : Visibility.Collapsed;
        Tell("");
        await Refresh();
    }

    private async Task Refresh()
    {
        Draw();
        foreach (var cheat in cheats.ToList())
        {
            cheat.State = await Api.GetCheatState(cheat.Mod, Game);
            Draw();
        }
    }

    private void Draw()
    {
        table.Fill(cheats, (a, b) => a == b);
        Offer();
    }

    private void Offer()
    {
        var picked = table.Picked;
        toggle.IsEnabled = picked != null;
        toggle.Content = picked?.Mod.IsButton == true ? "Apply" : picked?.State == CheatState.On ? "Turn off" : "Turn on";
    }

    private async Task Toggle()
    {
        if (table.Picked is not { } cheat) return;
        cheat.State = await Api.GetCheatState(cheat.Mod, Game);
        bool on = cheat.Mod.IsButton || cheat.State != CheatState.On;
        if (cheat.State == CheatState.Mismatch &&
            !await Shell.Ask("Write it anyway?", "The game holds other bytes than this cheat expects, so it was most likely made for another version. Writing it can crash the game.", "Write anyway", true)) return;

        await Api.SetCheat(cheat.Mod, on, Game);
        cheat.State = await Api.GetCheatState(cheat.Mod, Game);
        Draw();
        Shell.Toast(cheat.Mod.Name, cheat.Mod.IsButton ? "Applied" : on ? "On" : "Off");
    }

    private async Task AllOff()
    {
        foreach (var cheat in cheats.Where(c => !c.Mod.IsButton && c.State == CheatState.On)) await Api.SetCheat(cheat.Mod, false, Game);
        await Refresh();
    }

    private static Task Compare(Cheat cheat)
    {
        var lines = new Table<CheatLine>(("Offset", 0, l => (l.Section is > 0 ? $"section {l.Section} + " : "") + Ui.Hex(l.Offset)), ("Off", 250, l => Ui.Hex(l.Off)), ("On", 250, l => Ui.Hex(l.On)));
        lines.Fill(cheat.Mod.Lines);
        Shell.Sheet(cheat.Mod.Name, lines, 760, 420);
        return Task.CompletedTask;
    }

    private async Task PickFile()
    {
        var picker = new OpenFileDialog { Filter = "Cheats|*.json;*.shn" };
        if (picker.ShowDialog() != true) return;
        string name = Path.GetFileName(picker.FileName);
        var source = new Source(name, Path.GetExtension(name).TrimStart('.').ToLowerInvariant(), "from this PC", Text: await File.ReadAllTextAsync(picker.FileName));
        await Open(source);
        found.Insert(0, source);
        Offer(0);
    }

    private async Task Save()
    {
        if (current == null) return;
        string local = Path.Combine(Path.GetTempPath(), Path.GetRandomFileName());
        await File.WriteAllTextAsync(local, text);
        try
        {
            string path = $"{Folder}{current.Kind}/{current.File}";
            await Api.UploadFile(local, path);
            save.Visibility = Visibility.Collapsed;
            Shell.Toast("Saved to the console", path);
        }
        finally
        {
            File.Delete(local);
        }
    }
}
