using System.Collections.ObjectModel;
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Data;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Threading;
using ConsoleManager.Pages;
using NexusFramework;

namespace ConsoleManager;

public interface IPage
{
    Task Show();
    void Hide() { }
}

public partial class MainWindow : Window
{
    private static readonly (string Title, Func<UserControl> Make)[] PageList =
    [
        ("Overview", () => new OverviewPage()),
        ("Applications", () => new AppsPage()),
        ("Payloads", () => new PayloadsPage()),
        ("Files", () => new FilesPage()),
        ("Processes", () => new ProcessesPage()),
        ("Memory", () => new MemoryPage()),
        ("Cheats", () => new CheatsPage()),
        ("Debugger", () => new DebuggerPage()),
        ("Kernel", () => new KernelPage()),
        ("System", () => new SystemPage()),
        ("Log", () => new LogPage()),
    ];

    private static readonly TimeSpan LookEvery = TimeSpan.FromSeconds(15);

    private const int MissesBeforeGone = 3;

    private readonly ConsoleBook book = new();
    private readonly ObservableCollection<ConsoleItem> consoles = [];
    private readonly Dictionary<string, UserControl> pages = [];
    private readonly DispatcherTimer look = new() { Interval = LookEvery };
    private TaskCompletionSource<string[]?>? dialog;
    private bool looking, busy, inSettings;

    private static Session Session => Session.Current;

    public MainWindow()
    {
        InitializeComponent();

        Width = Math.Clamp(Settings.Current.Width, MinWidth, SystemParameters.WorkArea.Width);
        Height = Math.Clamp(Settings.Current.Height, MinHeight, SystemParameters.WorkArea.Height);
        if (Settings.Current.Maximized) WindowState = WindowState.Maximized;

        foreach (var (title, _) in PageList)
        {
            var tab = new RadioButton { Content = title, Style = (Style)FindResource("Tab"), GroupName = "pages" };
            tab.Checked += (_, _) => ShowPage(title);
            Tabs.Children.Add(tab);
        }

        var view = (ListCollectionView)CollectionViewSource.GetDefaultView(consoles);
        view.GroupDescriptions!.Add(new PropertyGroupDescription(nameof(ConsoleItem.Section)));
        view.SortDescriptions.Add(new SortDescription(nameof(ConsoleItem.IsSaved), ListSortDirection.Descending));
        view.LiveGroupingProperties.Add(nameof(ConsoleItem.Section));
        view.LiveSortingProperties.Add(nameof(ConsoleItem.IsSaved));
        view.IsLiveGrouping = view.IsLiveSorting = true;
        Consoles.ItemsSource = view;
        Session.Changed += Draw;
        SourceInitialized += (_, _) => PaintTitleBar();
        look.Tick += async (_, _) => await Look();
        Loaded += async (_, _) => await Start();
        Draw();
    }

    private async Task Start()
    {
        foreach (var saved in book.Consoles)
            consoles.Add(new ConsoleItem(saved, true));
        Draw();
        look.Start();

        await Look();
        if (Session.Console != null) return;
        Consoles.SelectedItem = consoles.FirstOrDefault(c => c.IsDefault) ??
                                consoles.FirstOrDefault(c => c.Saved.IP == Settings.Current.LastConsole) ??
                                consoles.FirstOrDefault(c => c.IsSaved);
    }

    private async Task Look(bool asked = false)
    {
        if (looking) return;
        looking = true;

        try
        {
            var found = await Library.DiscoverConsoles();
            foreach (var console in found) Merge(console);

            var absent = consoles.Where(c => found.All(f => f.IP != c.Saved.IP)).ToList();
            await Task.WhenAll(absent.Select(CheckAbsent));
        }
        catch (Exception ex) when (ex is System.Net.Sockets.SocketException or System.IO.IOException)
        {
            if (asked) Shell.Toast("Could not search the network", ex.Message, Tone.Danger);
        }
        finally
        {
            looking = false;
        }

        Draw();
    }

    private void Merge(Definitions.DiscoveredConsole found)
    {
        var known = consoles.FirstOrDefault(c => c.Saved.Id.Length > 0 && c.Saved.Id == found.Id) ??
                    consoles.FirstOrDefault(c => c.Saved.IP == found.IP);

        if (known == null)
            consoles.Add(known = new ConsoleItem(new SavedConsole { Id = found.Id, Name = found.Name, Type = found.Type, IP = found.IP }, false));
        else if (known.Saved.IP != found.IP || known.Saved.Id != found.Id)
        {
            Move(known, found.IP);
            known.Saved.Id = found.Id;
            Keep(known);
        }

        known.Missed = 0;
        known.Presence = found.NexusRunning ? Presence.Nexus : found.Standby ? Presence.Resting : Presence.On;
    }

    private async Task CheckAbsent(ConsoleItem console)
    {
        var state = await Library.GetConsole(console.Saved.IP);
        console.Presence = state != null ? Presence.Nexus : Presence.Off;
        console.Missed = state != null ? 0 : console.Missed + 1;

        if (state != null && console.Type.Length == 0 && state.Type.Length > 0)
        {
            console.Saved.Type = state.Type;
            Keep(console);
        }
        if (!console.IsSaved && console.Missed >= MissesBeforeGone && console != Session.Console) consoles.Remove(console);
    }

    private static void Move(ConsoleItem console, string address)
    {
        var settings = Settings.Current;
        if (settings.DefaultConsole == console.Saved.IP) settings.DefaultConsole = address;
        if (settings.LastConsole == console.Saved.IP) settings.LastConsole = address;
        settings.Save();
        console.Saved.IP = address;
    }

    private void Keep(ConsoleItem console)
    {
        if (console.IsSaved) book.Save(console.Saved);
        console.Refresh();
    }

    private void Draw()
    {
        var console = Session.Console;
        bool on = Session.Connected;

        NoConsoles.Visibility = consoles.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
        PrivacyButton.Content = Settings.Current.HidePrivate ? "\uED1A" : "\uE7B3";
        PowerButton.Visibility = on ? Visibility.Visible : Visibility.Collapsed;
        LinkButton.Visibility = console != null ? Visibility.Visible : Visibility.Collapsed;
        LinkButton.Content = on ? "Disconnect" : busy ? "Connecting" : "Connect";
        LinkButton.IsEnabled = !busy;

        if (inSettings)
        {
            HeaderTitle.Text = "Settings";
            HeaderText.Text = "This app, and NexusFramework on the connected console";
        }
        else
        {
            HeaderTitle.Text = console?.Name ?? "Welcome";
            HeaderText.Text = console == null ? "Pick a console on the left"
                : on ? $"{(Settings.Current.HidePrivate ? "Address hidden" : console.Saved.IP)}   ·   firmware {Session.Api.Target.Firmware:0.00}   ·   NexusFramework {Session.Api.APIVersion.Version:0.00}, build {Session.Api.APIVersion.BuildNumber}"
                : $"{(Settings.Current.HidePrivate ? "Address hidden" : console.Saved.IP)}   ·   {console.Status}";
        }

        Tabs.Visibility = on && !inSettings ? Visibility.Visible : Visibility.Collapsed;
        Offline.Visibility = on || inSettings ? Visibility.Collapsed : Visibility.Visible;
        Body.Visibility = on || inSettings ? Visibility.Visible : Visibility.Collapsed;

        if (!on) DrawOffline(console);

        if (on && !inSettings && Tabs.Children.OfType<RadioButton>().All(t => t.IsChecked != true))
            ((RadioButton)Tabs.Children[0]).IsChecked = true;
        else if (!on && !inSettings)
            ClearPages();
    }

    private void DrawOffline(ConsoleItem? console)
    {
        var (title, text, main, other) = console == null
            ? ("Find your console", "Consoles on the same network show up by themselves. They have to be on, or in rest mode with networking kept on.", "Search network", "Add by address")
            : busy
                ? ("Connecting", "Talking to " + console.Name + ".", "", "")
                : console.Presence switch
                {
                    Presence.Nexus => ("Ready", "NexusFramework is running on " + console.Name + ".", "Connect", ""),
                    Presence.Resting => ("In rest mode", "Wake " + console.Name + " up, then start NexusFramework.", "Check again", ""),
                    Presence.On => ("NexusFramework is not running", "The console is on. Start it with a payload loader (port 9021) listening.", "Start Nexus", "Check again"),
                    Presence.Off => ("Not found", console.Name + " does not answer. Check that it is on and on this network, or try to start NexusFramework anyway.", "Check again", "Start Nexus"),
                    _ => ("Checking", "Looking for " + console.Name + ".", "Connect", "Start Nexus"),
                };

        OfflineTitle.Text = title;
        OfflineText.Text = text;
        OfflineMain.Content = main;
        OfflineOther.Content = other;
        OfflineMain.Visibility = main.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
        OfflineOther.Visibility = other.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
    }

    public T Open<T>(string title) where T : UserControl
    {
        CloseSheet();
        var tab = Tabs.Children.OfType<RadioButton>().First(t => (string)t.Content == title);
        if (tab.IsChecked == true && !inSettings) return (T)pages[title];
        tab.IsChecked = false;
        tab.IsChecked = true;
        return (T)pages[title];
    }

    public void OpenSheet(string title, UIElement body, double width, double height)
    {
        SheetTitle.Text = title;
        SheetBody.Content = body;
        SheetCard.Width = Math.Min(width, ActualWidth - 80);
        SheetCard.Height = double.IsNaN(height) ? double.NaN : Math.Min(height, ActualHeight - 90);
        SheetCard.MaxHeight = ActualHeight - 90;
        SheetLayer.Visibility = Visibility.Visible;
        SheetClose.Focus();
    }

    public void CloseSheet()
    {
        SheetLayer.Visibility = Visibility.Collapsed;
        SheetBody.Content = null;
    }

    private void OnSheetClose(object sender, RoutedEventArgs e) => CloseSheet();

    private void OnSheetShade(object sender, MouseButtonEventArgs e)
    {
        if (e.OriginalSource == SheetLayer) CloseSheet();
    }

    private void OnSheetKey(object sender, KeyEventArgs e)
    {
        if (e.Key != Key.Escape) return;
        CloseSheet();
        e.Handled = true;
    }

    private void ClearPages()
    {
        CloseSheet();
        (Body.Content as IPage)?.Hide();
        Body.Content = null;
        pages.Clear();
        foreach (RadioButton tab in Tabs.Children) tab.IsChecked = false;
    }

    private void ShowPage(string title)
    {
        inSettings = false;
        (Body.Content as IPage)?.Hide();

        if (!pages.TryGetValue(title, out var page))
            pages[title] = page = PageList.First(p => p.Title == title).Make();

        Body.Content = page;
        Draw();
        _ = Shell.Try(((IPage)page).Show, "Could not load " + title.ToLowerInvariant());
    }

    private async Task Link(ConsoleItem console, Func<Task> work, string failed)
    {
        if (busy) return;
        busy = true;
        Draw();

        if (await Shell.Try(work, failed))
        {
            Settings.Current.LastConsole = console.Saved.IP;
            Settings.Current.Save();
        }
        busy = false;
        Draw();
    }

    private Task Connect(ConsoleItem console) => Link(console, () => Session.Connect(console), "Could not connect");

    public Task RestartNexus() => Session.Console is { } console
        ? Link(console, Session.Restart, "Could not start NexusFramework")
        : Task.CompletedTask;

    private async void OnConsole(object sender, SelectionChangedEventArgs e)
    {
        if (Consoles.SelectedItem is not ConsoleItem console || busy) return;
        inSettings = false;
        ClearPages();
        Session.Select(console);
        if (console.Presence == Presence.Nexus) await Connect(console);
    }

    private async void OnLink(object sender, RoutedEventArgs e)
    {
        if (Session.Connected) await Shell.Try(Session.Disconnect, "Could not disconnect cleanly");
        else if (Session.Console != null) await Connect(Session.Console);
    }

    private void OnOfflineMain(object sender, RoutedEventArgs e) => OfflineAct((string)OfflineMain.Content);
    private void OnOfflineOther(object sender, RoutedEventArgs e) => OfflineAct((string)OfflineOther.Content);

    private async void OfflineAct(string what)
    {
        switch (what)
        {
            case "Search network": OnScan(this, new RoutedEventArgs()); break;
            case "Add by address": OnAdd(this, new RoutedEventArgs()); break;
            case "Check again": await Look(); break;
            case "Start Nexus": await RestartNexus(); break;
            case "Connect" when Session.Console != null: await Connect(Session.Console); break;
        }
    }

    private void OnScan(object sender, RoutedEventArgs e) => Shell.Run(ScanButton, async () =>
    {
        int before = consoles.Count;
        while (looking) await Task.Delay(100);
        await Look(asked: true);
        int more = consoles.Count - before;
        Shell.Toast(more > 0 ? $"Found {more} new console{(more == 1 ? "" : "s")}" : "No new consoles",
                    more > 0 ? "" : "Consoles have to be on, or in rest mode with networking kept on.", more > 0 ? Tone.Ok : Tone.Warn);
        Draw();
    }, "Could not search the network");

    private async void OnAdd(object sender, RoutedEventArgs e)
    {
        var values = await Shell.Prompt("Add a console", "The address is in the console's network settings.", "Add",
            new Field("Address", Hint: "192.168.1.50"), new Field("Name", Hint: "Optional"), new Field("Console", "PS5", Choices: ["PS5", "PS4"]));
        if (values == null) return;

        if (!System.Net.IPAddress.TryParse(values[0].Trim(), out var address))
        {
            Shell.Toast("That is not an address", "It looks like 192.168.1.50.", Tone.Danger);
            return;
        }

        string ip = address.ToString();
        var item = consoles.FirstOrDefault(c => c.Saved.IP == ip);
        if (item == null)
            consoles.Add(item = new ConsoleItem(new SavedConsole { IP = ip, Name = values[1].Trim(), Type = values[2] }, true));
        else if (values[1].Trim().Length > 0)
            item.Saved.Name = values[1].Trim();
        item.IsSaved = true;
        Keep(item);

        await Look();
        Consoles.SelectedItem = item;
        Draw();
    }

    private void OnSaveConsole(object sender, RoutedEventArgs e)
    {
        var console = Item(sender);
        console.IsSaved = true;
        Keep(console);
        Shell.Toast("Console saved", console.Name);
    }

    private void OnDefault(object sender, RoutedEventArgs e)
    {
        var console = Item(sender);
        Settings.Current.DefaultConsole = console.IsDefault ? "" : console.Saved.IP;
        Settings.Current.Save();
        foreach (var each in consoles) each.Refresh();
    }

    private async void OnEdit(object sender, RoutedEventArgs e)
    {
        var console = Item(sender);
        var values = await Shell.Prompt("Edit console", "The name is only used here. The address follows the console by itself when it changes.", "Save",
            new Field("Name", console.Name), new Field("Address", console.Saved.IP),
            new Field("Console", console.Type.Length > 0 ? console.Type : "PS5", Choices: ["PS5", "PS4"]));
        if (values == null) return;

        if (!System.Net.IPAddress.TryParse(values[1].Trim(), out var address))
        {
            Shell.Toast("That is not an address", "It looks like 192.168.1.50.", Tone.Danger);
            return;
        }
        if (consoles.Any(c => c != console && c.Saved.IP == address.ToString()))
        {
            Shell.Toast("Already in the list", "Another console has that address.", Tone.Danger);
            return;
        }

        if (console.Saved.IP != address.ToString())
        {
            if (Session.Console == console && Session.Connected) await Shell.Try(Session.Disconnect, "Could not disconnect cleanly");
            console.Saved.Id = "";
            Move(console, address.ToString());
        }
        if (values[0].Trim().Length > 0) console.Saved.Name = values[0].Trim();
        console.Saved.Type = values[2];
        Keep(console);
        await Look();
    }

    private void OnCopyAddress(object sender, RoutedEventArgs e) => Shell.Copy(Item(sender).Saved.IP, "Address");

    private async void OnRemove(object sender, RoutedEventArgs e)
    {
        var console = Item(sender);
        if (!await Shell.Ask($"Remove {console.Name}?", "It only leaves this list. Nothing on the console changes.", "Remove", true)) return;

        if (Session.Console == console)
        {
            if (Session.Connected) await Shell.Try(Session.Disconnect, "Could not disconnect cleanly");
            Session.Select(null);
        }
        book.Remove(console.Saved.IP);
        consoles.Remove(console);
        Draw();
    }

    private static ConsoleItem Item(object sender) => (ConsoleItem)((FrameworkElement)sender).DataContext;

    private void OnPrivacy(object sender, RoutedEventArgs e) => SetPrivate(!Settings.Current.HidePrivate);

    public void SetPrivate(bool hide)
    {
        Settings.Current.HidePrivate = hide;
        Settings.Current.Save();
        foreach (var console in consoles) console.Refresh();
        Draw();
        (Body.Content as OverviewPage)?.Draw();
    }

    private void OnPower(object sender, RoutedEventArgs e)
    {
        PowerButton.ContextMenu!.PlacementTarget = PowerButton;
        PowerButton.ContextMenu.IsOpen = true;
    }

    private async void OnPowerChoice(object sender, RoutedEventArgs e)
    {
        string what = (string)((MenuItem)sender).Tag;
        if (what == "Eject")
        {
            await Shell.Try(Session.Api.EjectDisc, "Could not eject the disc");
            return;
        }

        var state = Enum.Parse<Definitions.PowerStates>(what);
        string name = Session.Console?.Name ?? "the console";
        var (title, action) = state switch
        {
            Definitions.PowerStates.Standby => ($"Put {name} in rest mode?", "Rest mode"),
            Definitions.PowerStates.Reboot => ($"Restart {name}?", "Restart"),
            _ => ($"Turn off {name}?", "Turn off"),
        };
        if (!await Shell.Ask(title, "Unsaved progress in a running game is lost.", action, true)) return;
        await Shell.Try(() => Session.Api.SetPowerState(state), "The console refused");
    }

    private void OnSettings(object sender, RoutedEventArgs e)
    {
        (Body.Content as IPage)?.Hide();
        foreach (RadioButton tab in Tabs.Children) tab.IsChecked = false;

        inSettings = !inSettings || Body.Content is not SettingsPage;
        if (!inSettings)
        {
            Body.Content = null;
            Draw();
            return;
        }

        var page = new SettingsPage();
        Body.Content = page;
        Draw();
        _ = Shell.Try(page.Show, "Could not load the settings");
    }

    public void PaintTitleBar()
    {
        nint handle = new WindowInteropHelper(this).Handle;
        int dark = Settings.Current.Light ? 0 : 1;
        var color = Palette.Get("Field");
        int caption = color.R | color.G << 8 | color.B << 16;
        DwmSetWindowAttribute(handle, 20, ref dark, sizeof(int));
        DwmSetWindowAttribute(handle, 35, ref caption, sizeof(int));
    }

    [DllImport("dwmapi.dll")]
    private static extern int DwmSetWindowAttribute(nint window, int attribute, ref int value, int size);

    public void ShowToast(string title, string text, Tone tone)
    {
        var body = new StackPanel();
        body.Children.Add(new TextBlock { Text = title, Style = (Style)FindResource("Heading"), FontSize = 13, TextWrapping = TextWrapping.Wrap });
        if (text.Length > 0)
            body.Children.Add(new TextBlock { Text = text, Style = (Style)FindResource("Quiet"), Margin = new Thickness(0, 3, 0, 0) });

        var toast = new Border
        {
            Style = (Style)FindResource("Card"),
            Padding = new Thickness(14, 11, 14, 11),
            Margin = new Thickness(0, 8, 0, 0),
            BorderThickness = new Thickness(3, 1, 1, 1),
            Child = body
        };
        toast.SetResourceReference(Border.BackgroundProperty, "Surface2");
        toast.SetResourceReference(Border.BorderBrushProperty, tone.ToString());
        toast.MouseLeftButtonUp += (_, _) => Toasts.Children.Remove(toast);
        Toasts.Children.Add(toast);

        var timer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(tone == Tone.Danger ? 8 : 4) };
        timer.Tick += (_, _) =>
        {
            timer.Stop();
            Toasts.Children.Remove(toast);
        };
        timer.Start();
    }

    public Task<string[]?> ShowDialog(string title, string text, string action, bool danger, Field[] fields)
    {
        dialog?.TrySetResult(null);
        dialog = new TaskCompletionSource<string[]?>();

        DialogTitle.Text = title;
        DialogText.Text = text;
        DialogText.Visibility = text.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
        DialogAction.Content = action;
        DialogAction.Style = (Style)FindResource(danger ? "Dangerous" : "Primary");
        DialogFields.Children.Clear();

        foreach (var field in fields)
        {
            DialogFields.Children.Add(new TextBlock { Text = field.Label, Style = (Style)FindResource("Label"), Margin = new Thickness(0, 16, 0, 5) });
            DialogFields.Children.Add(field.Choices != null
                ? new ComboBox { ItemsSource = field.Choices, SelectedItem = field.Value }
                : field.Lines
                    ? new TextBox { Text = field.Value, Tag = field.Hint, Style = (Style)FindResource("Area"), Height = 96 }
                    : new TextBox { Text = field.Value, Tag = field.Hint });
        }

        Overlay.Visibility = Visibility.Visible;
        Dispatcher.BeginInvoke(DispatcherPriority.Input, () =>
        {
            if (DialogFields.Children.OfType<TextBox>().FirstOrDefault() is { } first)
            {
                first.Focus();
                first.SelectAll();
            }
            else DialogAction.Focus();
        });
        return dialog.Task;
    }

    private void CloseDialog(string[]? result)
    {
        Overlay.Visibility = Visibility.Collapsed;
        dialog?.TrySetResult(result);
        dialog = null;
    }

    private void OnDialogCancel(object sender, RoutedEventArgs e) => CloseDialog(null);

    private void OnDialogAction(object sender, RoutedEventArgs e) => CloseDialog(DialogFields.Children.OfType<Control>()
        .Select(c => c is ComboBox box ? (string)box.SelectedItem : ((TextBox)c).Text).ToArray());

    private void OnDialogKey(object sender, KeyEventArgs e)
    {
        if (e.Key == Key.Escape) CloseDialog(null);
        else if (e.Key == Key.Enter && e.OriginalSource is TextBox { AcceptsReturn: false }) OnDialogAction(sender, e);
        else return;
        e.Handled = true;
    }

    protected override async void OnClosing(CancelEventArgs e)
    {
        if (Session.Debugging)
        {
            e.Cancel = true;
            await Shell.Try(Session.StopDebugging, "Could not detach the debugger");
            Session.Debugging = false;
            Close();
            return;
        }
        Settings.Current.Maximized = WindowState == WindowState.Maximized;
        if (WindowState == WindowState.Normal) (Settings.Current.Width, Settings.Current.Height) = (ActualWidth, ActualHeight);
        Settings.Current.Save();
        (Body.Content as IPage)?.Hide();
        base.OnClosing(e);
    }
}
