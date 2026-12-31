using System.Globalization;
using System.Reflection;
using System.Windows;
using System.Windows.Controls;
using NexusFramework;

namespace ConsoleManager.Pages;

public sealed record Fact(string Label, string Value, bool Secret = false)
{
    public string Shown => Secret && Settings.Current.HidePrivate ? "Hidden" : Value;
}

public partial class OverviewPage : UserControl, IPage
{
    private sealed class Vital
    {
        public readonly TextBlock Figure = new() { Style = Find("Figure") };
        public readonly TextBlock Note = new() { Style = Find("Quiet"), TextWrapping = TextWrapping.NoWrap, TextTrimming = TextTrimming.CharacterEllipsis };
        public readonly ProgressBar Bar = new() { Maximum = 100, Margin = new Thickness(0, 9, 0, 0) };

        public static Style Find(string name) => (Style)Application.Current.FindResource(name);

        public void Set(string figure, string note, double percent, double warn)
        {
            Figure.Text = figure;
            Note.Text = note;
            Bar.Value = percent;
            Bar.SetResourceReference(ForegroundProperty, percent >= warn ? "Warn" : "Accent");
        }
    }

    private sealed record Threshold(int Limit, string Text)
    {
        public override string ToString() => Text;
    }

    private static readonly (string Text, Definitions.FrontLight State)[] Lights =
    [
        ("On", Definitions.FrontLight.On), ("Standby", Definitions.FrontLight.Standby),
        ("Waking up", Definitions.FrontLight.StandbyBoot), ("Going to rest", Definitions.FrontLight.StandbyShutdown),
        ("Turning off", Definitions.FrontLight.Shutdown),
    ];

    private readonly Dictionary<string, Vital> vitals = [];
    private bool ready;

    private static Session Session => Session.Current;

    public OverviewPage()
    {
        InitializeComponent();

        foreach (string name in new[] { "CPU", "SoC", "CPU load", "Memory", "Video memory", "Storage" })
        {
            var vital = vitals[name] = new Vital();
            var stack = new StackPanel();
            stack.Children.Add(new TextBlock { Text = name, Style = Vital.Find("Quiet") });
            stack.Children.Add(vital.Figure);
            stack.Children.Add(vital.Note);
            stack.Children.Add(vital.Bar);
            Vitals.Children.Add(new Border { Style = Vital.Find("Card"), Padding = new Thickness(13, 11, 13, 13), Margin = new Thickness(5, 0, 5, 0), Child = stack });
        }

        Light.ItemsSource = Lights.Select(l => l.Text).ToList();
        Light.SelectedIndex = 0;
        ready = true;
    }

    public async Task Show()
    {
        Session.Updated -= Draw;
        Session.Updated += Draw;
        Draw();

        if (NotifyIcon.Items.Count == 0)
        {
            var names = Session.IsPS5 ? typeof(NotificationIcons) : typeof(NotificationIcons.PS4);
            NotifyIcon.ItemsSource = new[] { "NexusFramework logo" }.Concat(names.GetFields(BindingFlags.Public | BindingFlags.Static)
                .Where(f => f.IsLiteral).Select(f => (string)f.GetRawConstantValue()!)).ToList();
            NotifyIcon.SelectedIndex = 0;
        }

        var fan = await Session.Api.GetFanThreshold();
        int limit = fan.Read ? fan.Current : fan.Default;
        var limits = Enumerable.Range(fan.Min, Math.Max(1, fan.Max - fan.Min + 1)).ToList();
        if (!limits.Contains(limit)) limits.Add(limit);
        limits.Sort();

        Fan.ItemsSource = limits.Select(t => new Threshold(t, $"{t}°C" + (t == fan.Default ? " (default)" : t == limit ? " (now)" : ""))).ToList();
        Fan.SelectedIndex = limits.IndexOf(limit);
    }

    public void Hide() => Session.Updated -= Draw;

    public void Draw()
    {
        if (!Session.Connected) return;
        var (api, stats, target) = (Session.Api, Session.Stats, Session.Api.Target);
        bool game = Session.GameRunning;

        AppImage.ImageSource = Session.AppIcon;
        AppState.Text = game ? "Now running" : "Nothing running";
        AppName.Text = game ? Session.AppName : "Home screen";
        AppText.Text = game ? $"{Session.AppId}   ·   PID {Session.AppPid}" : "Start a game from the Applications tab";
        CloseButton.Visibility = game ? Visibility.Visible : Visibility.Collapsed;

        vitals["CPU"].Set($"{stats.CpuTemp}°C", stats.CpuTemp >= 80 ? "Hot" : "Normal", stats.CpuTemp, 80);
        vitals["SoC"].Set($"{stats.SocTemp}°C", stats.SocTemp >= 80 ? "Hot" : "Normal", stats.SocTemp, 80);
        vitals["CPU load"].Set($"{stats.CpuAverage:0}%", $"{stats.Threads:N0} threads", stats.CpuAverage, 90);
        Memory("Memory", stats.RamUsedMB, stats.RamTotalMB);
        Memory("Video memory", stats.VramUsedMB, stats.VramTotalMB);
        double.TryParse(target.Storage.PercentageUsed.TrimEnd('%', ' '), NumberStyles.Float, CultureInfo.InvariantCulture, out double used);
        vitals["Storage"].Set($"{used:0}%", target.Storage.Free + " free", used, 85);

        LoadGraph.Set(0, 100, "%", new Line("Load", "Accent", Session.Load));
        HeatGraph.Set(30, 100, "°", new Line("SoC", "Warn", Session.Soc), new Line("CPU", "Accent", Session.Cpu));

        Facts.ItemsSource = new List<Fact>
        {
            new("Model", $"{Session.Console?.Type} {target.Model}".Trim()),
            new("Firmware", $"{target.Firmware.ToString("0.00", CultureInfo.InvariantCulture)} {target.ConsoleType}".Trim()),
            new("User", target.Username),
            new("Up for", target.Uptime),
            new("Address", target.IP, true),
            new("PSID", target.PSID, true),
            new("IDPS", target.IDPS, true),
        };
    }

    private void Memory(string name, int used, int total)
    {
        if (total <= 0 || used <= 0) vitals[name].Set("–", "Shown while a game runs", 0, 90);
        else vitals[name].Set($"{used / 1024.0:0.0} GB", $"of {total / 1024.0:0.0} GB", used * 100.0 / total, 90);
    }

    private void OnGraphSize(object sender, SizeChangedEventArgs e)
        => Graphs.Children.OfType<Border>().ToList().ForEach(b => b.Visibility = e.NewSize.Height < 70 ? Visibility.Collapsed : Visibility.Visible);

    private void OnCopy(object sender, RoutedEventArgs e)
    {
        var fact = (Fact)((FrameworkElement)sender).DataContext;
        if (fact.Value.Length > 0) Shell.Copy(fact.Value, fact.Label);
    }

    private async void OnClose(object sender, RoutedEventArgs e)
    {
        if (await Shell.Ask($"Close {Session.AppName}?", "Unsaved progress is lost.", "Close game", true))
            Shell.Run(sender, Session.Api.ExitApplication, "Could not close the game");
    }

    private void OnNotify(object sender, RoutedEventArgs e) => Shell.Run(sender, async () =>
    {
        if (NotifyText.Text.Trim().Length == 0) throw new InvalidOperationException("Type a message first.");
        await Session.Api.SendNotification(NotifyText.Text.Replace("\r\n", "\n"),
            icon: NotifyIcon.SelectedIndex > 0 ? (string)NotifyIcon.SelectedItem : null);
        Shell.Toast("Notification sent");
    }, "Could not send the notification");

    private void OnNotifyMore(object sender, RoutedEventArgs e) => Shell.Run(sender, async () =>
    {
        var fields = new List<Field> { new("Message", NotifyText.Text, Lines: true), new("Picture", Hint: "A link, a path on the console, or an icon name") };
        if (Session.IsPS5) fields.AddRange([new Field("Second line"), new Field("Button text"), new Field("Button link", Hint: "pssettings:play?mode=settings")]);
        var values = await Shell.Prompt("Send a notification", "Leave what you do not need empty.", "Send", [.. fields]);
        if (values == null) return;

        string? Given(int index) => index < values.Length && values[index].Trim().Length > 0 ? values[index].Trim() : null;
        if (Given(0) == null) throw new InvalidOperationException("Type a message first.");
        await Session.Api.SendNotification(values[0].Trim().Replace("\r\n", "\n"), Given(2), Given(3), Given(4), Given(1));
        Shell.Toast("Notification sent");
    }, "Could not send the notification");

    private void OnBuzz(object sender, RoutedEventArgs e)
        => Shell.Run(sender, () => Session.Api.AlarmBuzzer(Enum.Parse<Definitions.BuzzerModes>((string)(((Button)sender).Tag ?? ((ComboBoxItem)Buzz.SelectedItem).Tag))), "The buzzer did not sound");

    private void OnLight(object sender, SelectionChangedEventArgs e)
    {
        if (ready && Session.Connected)
            Shell.Run(sender, () => Session.Api.SetFrontLight(Lights[Light.SelectedIndex].State), "Could not change the light");
    }

    private void OnFan(object sender, RoutedEventArgs e) => Shell.Run(sender, async () =>
    {
        if (Fan.SelectedItem is not Threshold wanted) return;
        await Session.Api.SetFanThreshold(wanted.Limit);
        Shell.Toast("Fan threshold set", $"The fan speeds up at {wanted.Limit}°C, until the console restarts.");
    }, "Could not set the fan threshold");
}
