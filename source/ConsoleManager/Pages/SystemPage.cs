using System.Windows;
using System.Windows.Controls;
using NexusFramework;
using static NexusFramework.Definitions;

namespace ConsoleManager.Pages;

public sealed class SystemPage : UserControl, IPage
{
    private readonly System.Windows.Controls.Primitives.UniformGrid network = new() { Columns = 3 };
    private readonly UniformGridPanel cores = new();
    private readonly TextBlock coreText = Ui.Text("");
    private readonly Table<StorageMount> storage = new(("Mounted at", 0, m => m.MountPoint), ("Type", 84, m => m.Type), ("Size", 82, m => Shell.Size(m.Total)),
        ("Free", 82, m => Shell.Size(m.Free)), ("Full", 56, m => $"{(m.Total - m.Free) * 100.0 / m.Total:0}%"), ("Access", 84, m => m.ReadOnly ? "Read only" : "Writable"));
    private readonly Table<ConsoleUser> users = new(("User", 0, u => u.Name), ("User ID", 110, u => $"0x{u.Id:X8}"), ("Now", 80, u => u.Foreground ? "In use" : ""));
    private readonly TextBox key = Ui.Box("Key, 0x02000000", mono: true), value = Ui.Box("Value", mono: true), link;
    private readonly ComboBox kind = Ui.Pick(["Number", "Text"]);

    private static Session Session => Session.Current;
    private static Library Api => Session.Current.Api;

    private sealed class UniformGridPanel : System.Windows.Controls.Primitives.UniformGrid
    {
        public UniformGridPanel() => Rows = 1;
    }

    public SystemPage()
    {
        kind.Width = 110;
        link = Ui.Box("pssettings:play?mode=settings", mono: true, enter: () => _ = Shell.Try(OpenLink, "Could not open it"));
        storage.Opened += m => _ = Browse(m);
        storage.Menu("Browse", Browse, "Could not open it");
        storage.Menu("Copy path", m => { Shell.Copy(m.MountPoint, "Path"); return Task.CompletedTask; }, "");

        var registry = Ui.Card("Registry", "The console's own settings", Ui.Stack(Ui.Line(key, kind, Ui.Button("Read", ReadRegistry, "Could not read it")),
            Ui.Line(value, Ui.Button("Change", WriteRegistry, "Could not change it", "Dangerous"))));
        var tools = Ui.Card("Tools", "", Ui.Stack(Ui.Labelled("Open a system link", Ui.Line(link, Ui.Button("Open", OpenLink, "Could not open it"))),
            Ui.Wrap(Ui.Button("Clear cache", ClearCache, "Could not clear it"), Ui.Button("Eject", () => Api.EjectDisc(), "Could not eject the disc"),
                Ui.Button("Restart home screen", RestartHome, "Could not restart it", "Dangerous"))));

        var left = Ui.Rows((0, Ui.Card("Network", "", network, Ui.Icon("\uE72C", "Reload", LoadNetwork, "Could not read the network"))),
            (1.2, Ui.Card("Storage", "", storage, Ui.Icon("\uE72C", "Reload", LoadStorage, "Could not read the storage"))), (1, Ui.Card("Users", "", users)));
        var right = Ui.Rows((1, Ui.Card("Processor cores", "", Ui.Filled(coreText, cores))), (0, tools), (0, registry));
        Content = Ui.AtLeast(640, Ui.Columns((1.35, left), (1, right)));
    }

    public async Task Show()
    {
        Session.Updated -= DrawCores;
        Session.Updated += DrawCores;
        DrawCores();
        await Task.WhenAll(LoadNetwork(), LoadStorage(), LoadUsers());
    }

    public void Hide() => Session.Updated -= DrawCores;

    private void DrawCores()
    {
        var stats = Session.Stats;
        float speed = Session.Api.Target.CPUFrequency;
        coreText.Text = $"{stats.CpuAverage:0}% on average, {stats.Threads:N0} threads" + (speed > 0 ? $", {(speed > 100 ? speed / 1000 : speed):0.00} GHz" : "");

        if (cores.Children.Count != stats.CpuCores.Length)
        {
            cores.Children.Clear();
            for (int i = 0; i < stats.CpuCores.Length; i++)
            {
                var well = new Border { CornerRadius = new CornerRadius(4), Margin = new Thickness(2, 0, 2, 0), ClipToBounds = true, Child = new Border { CornerRadius = new CornerRadius(4), VerticalAlignment = VerticalAlignment.Bottom } };
                well.SetResourceReference(Border.BackgroundProperty, "Surface3");
                ((Border)well.Child).SetResourceReference(Border.BackgroundProperty, "Accent");
                cores.Children.Add(well);
            }
        }
        for (int i = 0; i < stats.CpuCores.Length; i++)
        {
            var well = (Border)cores.Children[i];
            ((Border)well.Child).Height = Math.Clamp(stats.CpuCores[i], 2, 100) / 100 * Math.Max(cores.ActualHeight, 40);
            well.ToolTip = $"Core {i}: {stats.CpuCores[i]:0}%";
        }
    }

    private async Task LoadNetwork()
    {
        var n = await Api.GetNetworkInfo();
        bool hide = Settings.Current.HidePrivate;
        network.Children.Clear();
        void Fact(string label, string text, bool secret = false)
        {
            if (text.Length == 0) return;
            var stack = new StackPanel { Margin = new Thickness(0, 0, 10, 12) };
            stack.Children.Add(Ui.Text(label));
            stack.Children.Add(new TextBlock { Text = secret && hide ? "Hidden" : text, TextTrimming = TextTrimming.CharacterEllipsis, Margin = new Thickness(0, 2, 0, 0) });
            network.Children.Add(stack);
        }

        Fact("Connection", !n.Connected ? "Disconnected" : n.Wireless ? "Wi-Fi" : "Wired");
        Fact("Address", n.IP, true);
        Fact("Subnet mask", n.Netmask);
        Fact("Gateway", n.Gateway, true);
        Fact("DNS", string.Join(", ", n.Dns.Where(d => d.Length > 0)), true);
        Fact("MAC address", n.MAC, true);
        Fact("MTU", n.Mtu > 0 ? n.Mtu.ToString() : "");
        Fact("Host name", n.HostName);
        if (!n.Wireless) return;
        Fact("Wi-Fi network", n.SSID, true);
        Fact("Signal", $"{n.SignalPercent}%, {n.RssiDbm} dBm");
        Fact("Channel", n.Channel > 0 ? n.Channel.ToString() : "");
        Fact("Access point", n.BSSID, true);
    }

    private async Task LoadStorage() => storage.Fill((await Api.GetStorage()).Where(m => m.Total > 0).OrderByDescending(m => m.Total), (a, b) => a.MountPoint == b.MountPoint);
    private async Task LoadUsers() => users.Fill(await Api.GetUsers(), (a, b) => a.Id == b.Id);
    private static Task Browse(StorageMount mount) => Shell.Open<FilesPage>("Files").Browse(mount.MountPoint);

    private uint Key => (uint)Ui.Address(key.Text);

    private async Task ReadRegistry() => value.Text = kind.SelectedIndex == 0 ? (await Api.GetRegistryInt(Key)).ToString() : await Api.GetRegistryString(Key);

    private async Task WriteRegistry()
    {
        uint wanted = Key;
        if (!await Shell.Ask($"Change 0x{wanted:X8}?", "A wrong system setting can stop the console from starting properly.", "Change", true)) return;
        if (kind.SelectedIndex == 1) await Api.SetRegistryString(wanted, value.Text);
        else await Api.SetRegistryInt(wanted, int.TryParse(value.Text.Trim(), out int number) ? number : throw new InvalidOperationException("The value is a whole number."));
        await ReadRegistry();
        Shell.Toast("Setting changed", $"0x{wanted:X8}");
    }

    private async Task OpenLink()
    {
        if (link.Text.Trim().Length == 0) throw new InvalidOperationException("Type a link first.");
        await Api.LaunchURI(link.Text.Trim());
        Shell.Toast("Opened", link.Text.Trim());
    }

    private static async Task ClearCache() => Shell.Toast("Web cache cleared", Shell.Count(await Api.ClearWebCache(), "file"));

    private static async Task RestartHome()
    {
        if (!await Shell.Ask("Restart the home screen?", "For a home screen that has locked up. A running game may close, and the console may need a restart if it does not come back.", "Restart", true)) return;
        var home = await Api.FindProcess("SceShellUI") ?? throw new InvalidOperationException("The home screen is not running.");
        await Api.KillProcess(ProcessTarget.Pid(home.PID));
        Shell.Toast("Home screen restarting");
    }
}
