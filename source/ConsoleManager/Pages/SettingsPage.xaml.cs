using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using NexusFramework;

namespace ConsoleManager.Pages;

public sealed record StartupRow(Definitions.StartupCommand Command)
{
    public string Name => Command.Path.TrimStart('/');

    public string Text => (Command.Title.Length == 0 ? "When Nexus starts" :
                           Command.Title == Definitions.StartupCommand.AnyGame ? "When any game starts" : $"When {Command.Title} starts") +
                          (Command.WaitSeconds > 0 ? $", after {Command.WaitSeconds} s" : "") +
                          (Command.Parameters.Count > 0 ? "   ·   " + string.Join("  ", Command.Parameters.Select(p => $"{p.Key}={p.Value}")) : "");
}

public partial class SettingsPage : UserControl, IPage
{
    private const string OnNexus = "Nexus starts", OnAnyGame = "Any game starts", OnOneGame = "One game starts";

    private List<Definitions.StartupCommand> startup = [];

    private static Session Session => Session.Current;
    private static MainWindow Window => (MainWindow)Application.Current.MainWindow;

    public SettingsPage()
    {
        InitializeComponent();
        Light.IsChecked = Settings.Current.Light;
        Private.IsChecked = Settings.Current.HidePrivate;
        DrawAccents();
    }

    public async Task Show()
    {
        var own = Session.Api.LibraryVersion;
        bool on = Session.Connected;

        NexusButtons.Visibility = DebugTools.Visibility = DebugText.Visibility = ConsoleSide.Visibility =
            on ? Visibility.Visible : Visibility.Collapsed;
        NoConsole.Visibility = on ? Visibility.Collapsed : Visibility.Visible;
        Versions.Text = $"Library {own.Version:0.00}, build {own.BuildNumber}";
        if (!on) return;

        var running = Session.Api.APIVersion;
        Versions.Text += $"\nOn the console {running.Version:0.00}, build {running.BuildNumber}, {running.BuildDate}";

        DrawServer(await Session.Api.GetPs4DebugServer());
        startup = await Session.Api.GetStartupCommands();
        DrawStartup();
        DrawAccess(await Session.Api.GetAccessList());
    }

    private void DrawAccents()
    {
        Accents.Children.Clear();
        foreach (string accent in Palette.Accents)
        {
            var dot = new Button
            {
                Style = (Style)FindResource("Icon"),
                Tag = accent,
                Width = 28,
                Height = 28,
                Margin = new Thickness(0, 0, 8, 8),
                Background = (Brush)new BrushConverter().ConvertFromString(accent)!,
                Foreground = Brushes.White,
                FontSize = 12,
                Content = accent == Settings.Current.Accent ? "\uE73E" : ""
            };
            dot.Click += (_, _) =>
            {
                Settings.Current.Accent = accent;
                Look();
            };
            Accents.Children.Add(dot);
        }

        bool own = !Palette.Accents.Contains(Settings.Current.Accent);
        Accents.Children.Add(Swatch(own ? Settings.Current.Accent : null, own ? "\uE73E" : "\uE710", "Pick any accent color", "Accent", Settings.Current.Accent,
            color => Settings.Current.Accent = color));

        OwnColors.Children.Clear();
        foreach (var (name, text) in Palette.Custom)
        {
            var color = Palette.Get(name);
            string now = $"#{color.R:X2}{color.G:X2}{color.B:X2}";
            OwnColors.Children.Add(Swatch(now, "", text, text, now, picked => Settings.Current.Colors[name] = picked));
        }
        ResetColors.Visibility = Settings.Current.Colors.Count > 0 ? Visibility.Visible : Visibility.Hidden;
    }

    private Button Swatch(string? color, string glyph, string tip, string title, string start, Action<string> take)
    {
        var button = new Button
        {
            Style = (Style)FindResource("Icon"), Width = 28, Height = 28, Margin = new Thickness(0, 0, 8, 8), FontSize = 12, Content = glyph, ToolTip = tip,
            BorderThickness = new Thickness(1)
        };
        button.SetResourceReference(BorderBrushProperty, "LineStrong");
        if (color != null) (button.Background, button.Foreground) = ((Brush)new BrushConverter().ConvertFromString(color)!, Brushes.White);
        button.Click += (_, _) =>
        {
            var picker = new ColorPicker(start);
            var use = new Button { Content = "Use it", Style = (Style)FindResource("Primary"), HorizontalAlignment = HorizontalAlignment.Right, Margin = new Thickness(0, 16, 0, 0), MinWidth = 90 };
            use.Click += (_, _) =>
            {
                take(picker.Value);
                Shell.CloseSheet();
                Look();
            };
            picker.Children.Add(use);
            Shell.Sheet(title, picker, 366);
        };
        return button;
    }

    private void OnResetColors(object sender, RoutedEventArgs e)
    {
        Settings.Current.Colors.Clear();
        Look();
    }

    private void Look()
    {
        Settings.Current.Save();
        Palette.Apply(Settings.Current.Light, Settings.Current.Accent);
        Window.PaintTitleBar();
        DrawAccents();
    }

    private void DrawServer(Definitions.Ps4DebugServer server)
    {
        DebugTools.IsChecked = server.Enabled;
        DebugText.Text = !server.Enabled ? "PS4 Cheater, Reaper Studio and the like cannot connect."
            : server.Listening ? $"Listening on ports {server.Port} and {server.Frame4Port}. {server.Clients} connected."
            : "Another debugger payload holds the port.";
    }

    private void DrawStartup()
    {
        Startup.ItemsSource = startup.Select(c => new StartupRow(c)).ToList();
        NoStartup.Visibility = startup.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
    }

    private void DrawAccess(Definitions.AccessList access)
    {
        Access.Text = string.Join(Environment.NewLine, access.Addresses);
        AccessText.Text = access.Restricted ? "This PC is always kept in the list." : "Everyone on the network can use it now.";
    }

    private void OnLook(object sender, RoutedEventArgs e)
    {
        Settings.Current.Light = Light.IsChecked == true;
        Look();
    }

    private void OnPrivate(object sender, RoutedEventArgs e) => Window.SetPrivate(Private.IsChecked == true);

    private void OnDebugTools(object sender, RoutedEventArgs e)
        => Shell.Run(sender, async () => DrawServer(await Session.Api.SetPs4DebugServer(DebugTools.IsChecked == true)), "Could not change the server");

    private async void OnRestart(object sender, RoutedEventArgs e)
    {
        if (await Shell.Ask("Restart NexusFramework?", "The copy that came with this app is sent to the console and replaces the running one.", "Restart"))
            await Window.RestartNexus();
    }

    private async void OnUnload(object sender, RoutedEventArgs e)
    {
        if (!await Shell.Ask("Unload NexusFramework?", "It stops until it is sent to the console again.", "Unload", true)) return;
        await Shell.Try(Session.Unload, "Could not unload");
        await Shell.Try(Show, "Could not load the settings");
    }

    private async Task SaveStartup(List<Definitions.StartupCommand> wanted)
    {
        startup = await Session.Api.SetStartupCommands(wanted);
        DrawStartup();
    }

    private void OnAddStartup(object sender, RoutedEventArgs e) => Shell.Run(sender, async () =>
    {
        var values = await Shell.Prompt("Add a startup command", "", "Add",
            new Field("Command", Hint: "fan_threshold"),
            new Field("Parameters, one per line", Hint: "limit=70", Lines: true),
            new Field("When", OnNexus, Choices: [OnNexus, OnAnyGame, OnOneGame]),
            new Field("Title ID, for one game", Hint: "CUSA00001"),
            new Field("Wait first, in seconds", "0"));
        if (values == null) return;

        var command = new Definitions.StartupCommand { Path = "/" + values[0].Trim().TrimStart('/') };
        foreach (string line in values[1].Split('\n', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries))
        {
            int at = line.IndexOf('=');
            if (at <= 0) throw new InvalidOperationException($"\"{line}\" is not name=value.");
            command.Parameters[line[..at].Trim()] = line[(at + 1)..].Trim();
        }
        command.Title = values[2] switch { OnAnyGame => Definitions.StartupCommand.AnyGame, OnOneGame => values[3].Trim().ToUpperInvariant(), _ => "" };
        if (values[2] == OnOneGame && command.Title.Length == 0) throw new InvalidOperationException("Give the game's title ID.");
        if (!int.TryParse(values[4], out int wait) || wait < 0) throw new InvalidOperationException("The wait is a number of seconds.");
        command.WaitSeconds = wait;

        await SaveStartup([.. startup, command]);
    }, "Could not add the command");

    private void OnRemoveStartup(object sender, RoutedEventArgs e)
    {
        var row = (StartupRow)((FrameworkElement)sender).DataContext;
        Shell.Run(sender, () => SaveStartup(startup.Where(c => c != row.Command).ToList()), "Could not remove the command");
    }

    private void OnSaveAccess(object sender, RoutedEventArgs e) => Shell.Run(sender, async () =>
    {
        var wanted = Access.Text.Split('\n', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries);
        DrawAccess(await Session.Api.SetAccessList(wanted));
        Shell.Toast("Saved");
    }, "Could not save the list");
}
