using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Threading;
using System.Runtime.InteropServices;
using NexusFramework;

namespace ConsoleManager.Pages;

public sealed class AppTile(Definitions.InstalledApp app) : Observable
{
    private ImageSource? icon;
    private bool running;

    public string TitleId => app.TitleId;
    public bool HasIcon => app.HasIcon;
    public string Name => app.Name.Length > 0 ? app.Name : app.TitleId;
    public string Version => app.Version;

    public bool Running
    {
        get => running;
        set => Set(ref running, value);
    }

    public string Text => app.Version.Length > 0 ? $"{app.TitleId} · v{app.Version}" : app.TitleId;

    public ImageSource? Icon
    {
        get => icon;
        set => Set(ref icon, value);
    }
}

public partial class AppsPage : UserControl, IPage
{
    public static readonly DependencyProperty ColumnsProperty =
        DependencyProperty.Register(nameof(Columns), typeof(int), typeof(AppsPage), new PropertyMetadata(5));

    private const double TileWidth = 158;
    private const int IconsAtOnce = 4;

    private readonly DispatcherTimer click = new() { Interval = TimeSpan.FromMilliseconds(GetDoubleClickTime()) };
    private List<AppTile> apps = [];
    private AppTile? clicked;

    private static Session Session => Session.Current;

    public int Columns
    {
        get => (int)GetValue(ColumnsProperty);
        set => SetValue(ColumnsProperty, value);
    }

    public AppsPage()
    {
        InitializeComponent();
        click.Tick += (_, _) =>
        {
            click.Stop();
            if (clicked != null && IsVisible) AppDetails.Open(clicked, app => Uninstall(app, false), app => Uninstall(app, true));
        };
    }

    [DllImport("user32.dll")]
    private static extern uint GetDoubleClickTime();

    public Task Show()
    {
        Session.Updated -= Mark;
        Session.Updated += Mark;
        Mark();
        return apps.Count > 0 ? Task.CompletedTask : Load();
    }

    public void Hide()
    {
        click.Stop();
        Session.Updated -= Mark;
    }

    private void Mark()
    {
        foreach (var app in apps) app.Running = Session.GameRunning && app.TitleId == Session.AppId;
    }

    private async Task Load()
    {
        var api = Session.Api;
        Count.Text = "Loading";
        apps = (await api.GetAppList()).Select(a => new AppTile(a)).OrderBy(a => a.Name, StringComparer.CurrentCultureIgnoreCase).ToList();
        Mark();
        Draw();

        using var slots = new SemaphoreSlim(IconsAtOnce);
        await Task.WhenAll(apps.Where(a => a.HasIcon).Select(async app =>
        {
            await slots.WaitAsync();
            try
            {
                if (api == Session.Api && Session.Connected) app.Icon = await Session.Icon(api, app.TitleId);
            }
            finally
            {
                slots.Release();
            }
        }));
    }

    private void Draw()
    {
        string wanted = Filter.Text.Trim();
        var shown = apps.Where(a => a.Name.Contains(wanted, StringComparison.CurrentCultureIgnoreCase) ||
                                    a.TitleId.Contains(wanted, StringComparison.OrdinalIgnoreCase)).ToList();
        Tiles.ItemsSource = shown;
        Count.Text = shown.Count == 1 ? "1 title" : $"{shown.Count} titles";
    }

    private void OnReload(object sender, RoutedEventArgs e) => Shell.Run(sender, Load, "Could not list the applications");
    private void OnFilter(object sender, TextChangedEventArgs e) => Draw();
    private void OnSize(object sender, SizeChangedEventArgs e) => Columns = Math.Max(2, (int)(e.NewSize.Width / TileWidth));

    private static AppTile Tile(object sender) => (AppTile)((FrameworkElement)sender).DataContext;

    private void OnLaunch(object sender, MouseButtonEventArgs e)
    {
        click.Stop();
        clicked = null;
        if ((e.OriginalSource as FrameworkElement)?.DataContext is AppTile app) Launch(app);
    }

    private void OnClick(object sender, MouseButtonEventArgs e)
    {
        click.Stop();
        if (e.ClickCount > 1 || (e.OriginalSource as FrameworkElement)?.DataContext is not AppTile app) return;
        if (launched.AddSeconds(1) > DateTime.UtcNow) return;
        clicked = app;
        click.Start();
    }

    private void OnDetails(object sender, RoutedEventArgs e)
        => AppDetails.Open(Tile(sender), app => Uninstall(app, false), app => Uninstall(app, true));

    private void OnKey(object sender, KeyEventArgs e)
    {
        if (e.Key == Key.Enter && Tiles.SelectedItem is AppTile app) Launch(app);
    }

    private void OnStart(object sender, RoutedEventArgs e) => Launch(Tile(sender));
    private void OnCopy(object sender, RoutedEventArgs e) => Shell.Copy(Tile(sender).TitleId, "Title ID");
    private void OnRemoveUpdate(object sender, RoutedEventArgs e) => Uninstall(Tile(sender), true);
    private void OnUninstall(object sender, RoutedEventArgs e) => Uninstall(Tile(sender), false);

    private static DateTime launched;

    public static async void Launch(AppTile app) => await Shell.Try(async () =>
    {
        launched = DateTime.UtcNow;
        await Session.Api.LaunchApplication(app.TitleId);
        Shell.Toast("Starting " + app.Name);
    }, "Could not start " + app.Name);

    private async void Uninstall(AppTile app, bool update)
    {
        bool sure = update
            ? await Shell.Ask($"Remove the update of {app.Name}?", "The game goes back to the version it was installed with.", "Remove update", true)
            : await Shell.Ask($"Uninstall {app.Name}?", "The game is deleted from the console. This cannot be undone.", "Uninstall", true);
        if (!sure) return;

        await Shell.Try(async () =>
        {
            await Session.Api.UninstallApp(app.TitleId, update);
            Shell.Toast(update ? "Update removed" : "Uninstalled", app.Name);
            await Load();
        }, update ? "Could not remove the update" : "Could not uninstall");
    }
}
