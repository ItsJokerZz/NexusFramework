using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using ConsoleManager.Pages;

namespace ConsoleManager;

public sealed class AppDetails : DockPanel
{
    private readonly AppTile app;
    private readonly Border tag = new() { CornerRadius = new CornerRadius(6), Padding = new Thickness(9, 2, 9, 3), HorizontalAlignment = HorizontalAlignment.Left };
    private readonly TextBlock tagText = new() { FontSize = 11.5, FontWeight = FontWeights.SemiBold };
    private readonly StackPanel facts = new();
    private readonly WrapPanel shortcuts = new() { Margin = new Thickness(0, 16, 0, 0) };
    private readonly Button main;

    private static Session Session => Session.Current;

    public static void Open(AppTile app, Action<AppTile> uninstall, Action<AppTile> removeUpdate)
        => Shell.Sheet(app.Name, new AppDetails(app, uninstall, removeUpdate), 580);

    private AppDetails(AppTile app, Action<AppTile> uninstall, Action<AppTile> removeUpdate)
    {
        this.app = app;
        tag.Child = tagText;

        var close = new Button { Content = "Close", MinWidth = 84 };
        close.Click += (_, _) => Shell.CloseSheet();
        var update = new Button { Content = "Remove update" };
        update.Click += (_, _) => Leave(removeUpdate);
        var remove = new Button { Content = "Uninstall", Style = Ui.Style("Dangerous") };
        remove.Click += (_, _) => Leave(uninstall);
        main = Ui.Button("Launch", Main, "The console refused", "Primary");
        main.MinWidth = 96;

        var buttons = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right, Margin = new Thickness(0, 22, 0, 0) };
        foreach (var button in new[] { close, update, remove, main })
        {
            button.Margin = new Thickness(buttons.Children.Count > 0 ? 8 : 0, 0, 0, 0);
            buttons.Children.Add(button);
        }
        SetDock(buttons, Dock.Bottom);
        Children.Add(buttons);

        var picture = new Border
        {
            Width = 148, Height = 148, CornerRadius = new CornerRadius(10), VerticalAlignment = VerticalAlignment.Top, Margin = new Thickness(0, 0, 20, 0),
            Background = app.Icon != null ? new ImageBrush(app.Icon) { Stretch = Stretch.UniformToFill } : (Brush)FindResource("Surface2"),
            Child = app.Icon == null ? Ui.Text("\uE7FC", "Glyph") : null
        };
        SetDock(picture, Dock.Left);
        Children.Add(picture);

        shortcuts.Children.Add(Shortcut("Cheats", () => Shell.Open<CheatsPage>("Cheats")));
        shortcuts.Children.Add(Shortcut("Memory", () => Shell.Open<MemoryPage>("Memory")));
        shortcuts.Children.Add(Shortcut("Debugger", () => Shell.Open<DebuggerPage>("Debugger")));
        shortcuts.Children.Add(Shortcut("Plugins", () => Shell.Open<ProcessesPage>("Processes")));

        var side = new StackPanel();
        side.Children.Add(facts);
        side.Children.Add(shortcuts);
        Children.Add(side);

        Loaded += (_, _) => Session.Updated += Draw;
        Unloaded += (_, _) => Session.Updated -= Draw;
        Draw();
    }

    private static Button Shortcut(string text, Action open)
    {
        var button = new Button { Content = text, Margin = new Thickness(0, 0, 6, 6) };
        button.Click += (_, _) => open();
        return button;
    }

    private void Leave(Action<AppTile> then)
    {
        Shell.CloseSheet();
        then(app);
    }

    private async Task Main()
    {
        if (!Running)
        {
            Shell.CloseSheet();
            AppsPage.Launch(app);
        }
        else if (await Shell.Ask($"Close {app.Name}?", "Unsaved progress is lost.", "Close game", true))
        {
            await Session.Api.ExitApplication();
            Shell.CloseSheet();
        }
    }

    private bool Running => Session.GameRunning && Session.AppId == app.TitleId;

    private void Draw()
    {
        bool running = Running;
        tagText.Text = running ? "Running" : "Not running";
        tagText.Foreground = running ? Brushes.White : (Brush)FindResource("Text2");
        tag.SetResourceReference(Border.BackgroundProperty, running ? "Ok" : "Surface3");
        main.Content = running ? "Close game" : "Launch";
        shortcuts.Visibility = running ? Visibility.Visible : Visibility.Collapsed;

        facts.Children.Clear();
        Fact("Title ID", new TextBlock { Text = app.TitleId });
        Fact("Version", new TextBlock { Text = app.Version.Length > 0 ? app.Version : "Unknown" });
        Fact("Status", tag);
        if (!running) return;

        var process = Session.Api.Process;
        Fact("Process", new TextBlock { Text = $"{process.Executable}, PID {process.PID}" });
        if (process.Region.Length > 0) Fact("Region", new TextBlock { Text = process.Region });
        if (process.SDKMinimum > 0) Fact("Needs firmware", new TextBlock { Text = process.SDKMinimum.ToString("0.00", System.Globalization.CultureInfo.InvariantCulture) });
        if (process.AppType.Length > 0) Fact("Type", new TextBlock { Text = process.AppType });
    }

    private void Fact(string label, FrameworkElement value)
    {
        (value.Parent as Panel)?.Children.Remove(value);
        var line = new DockPanel { Height = 29 };
        line.Children.Add(new TextBlock { Text = label, Style = Ui.Style("Quiet"), Width = 104, VerticalAlignment = VerticalAlignment.Center });
        value.VerticalAlignment = VerticalAlignment.Center;
        line.Children.Add(value);
        facts.Children.Add(line);
    }
}
