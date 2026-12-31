using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Threading;
using Microsoft.Win32;
using NexusFramework;

namespace ConsoleManager.Pages;

public sealed record PayloadRow(string File)
{
    public string Name => Path.GetFileName(File);
    public string Folder => Path.GetDirectoryName(File) ?? "";
}

public sealed record InstallRow(int Id, Definitions.InstallState Kind, string Name, double Percent, string Text)
{
    public string State => Kind.ToString();
    public bool Paused => Kind == Definitions.InstallState.Paused;
    public bool Active => Paused || Kind == Definitions.InstallState.Installing;
    public string PauseGlyph => Paused ? "\uE768" : "\uE769";
    public string PauseText => Paused ? "Resume" : "Pause";
}

public partial class PayloadsPage : UserControl, IPage
{
    private const string PayloadFolder = "/data/nexHEN/payloads";

    private readonly DispatcherTimer timer = new() { Interval = TimeSpan.FromSeconds(2) };

    private static Session Session => Session.Current;

    public PayloadsPage()
    {
        InitializeComponent();
        timer.Tick += async (_, _) =>
        {
            timer.Stop();
            await Refresh();
        };
    }

    public async Task Show()
    {
        LoaderText.Text = Session.IsPS5 ? "ELF files, through the console's payload loader" : "ELF or BIN files, through the console's payload loader";
        Draw();
        await LoadInstalls();
        await LoadConsole();
    }

    public void Hide() => timer.Stop();

    private async Task LoadConsole()
    {
        List<FileRow> files;
        try
        {
            files = (await Session.Api.ListDirectory(PayloadFolder)).Where(f => !f.IsDirectory && Runs(f.Name))
                .OrderBy(f => f.Name, StringComparer.CurrentCultureIgnoreCase).Select(f => new FileRow(f)).ToList();
        }
        catch (NexusFrameworkException)
        {
            files = [];
        }

        ConsoleFolder.Text = PayloadFolder;
        OnConsole.ItemsSource = files;
        ConsoleCard.Visibility = files.Count > 0 ? Visibility.Visible : Visibility.Collapsed;
        ConsoleRow.Height = files.Count > 0 ? new GridLength(1, GridUnitType.Star) : GridLength.Auto;
    }

    private static bool Runs(string file) => file.EndsWith(".elf", StringComparison.OrdinalIgnoreCase) ||
                                             file.EndsWith(".bin", StringComparison.OrdinalIgnoreCase) && !Session.IsPS5;

    private void OnSendConsole(object sender, RoutedEventArgs e)
    {
        var row = (FileRow)((FrameworkElement)sender).DataContext;
        Shell.Run(sender, async () =>
        {
            await Session.Api.RunPayload(row.Entry.Path);
            Shell.Toast("Payload sent", row.Entry.Name);
        }, "Could not send " + row.Entry.Name);
    }

    private void Draw()
    {
        Payloads.ItemsSource = Settings.Current.Payloads.Select(p => new PayloadRow(p)).ToList();
        Empty.Visibility = Settings.Current.Payloads.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
    }

    private async Task Refresh()
    {
        try
        {
            await LoadInstalls();
        }
        catch (Exception ex) when (ex is NexusFrameworkException or System.Net.Http.HttpRequestException or OperationCanceledException)
        {
            if (Session.Connected) timer.Start();
        }
    }

    private async Task LoadInstalls()
    {
        var installs = await Session.Api.GetInstalls();
        Installs.ItemsSource = Enumerable.Reverse(installs).Select(i => new InstallRow(
            i.Id, i.State, i.Name.Length > 0 ? i.Name : i.Source,
            i.State == Definitions.InstallState.Done ? 100 : i.Total > 0 ? i.Done * 100.0 / i.Total : 0,
            i.Error ?? (i.Total > 0 ? $"{Shell.Size(i.Done)} of {Shell.Size(i.Total)}" : i.ContentId))).ToList();
        NoInstalls.Visibility = installs.Count == 0 ? Visibility.Visible : Visibility.Collapsed;

        if (IsVisible && installs.Any(i => i.State is Definitions.InstallState.Installing or Definitions.InstallState.Paused)) timer.Start();
    }

    private void Add(IEnumerable<string> files)
    {
        var wanted = files.Where(f => Path.GetExtension(f).ToLowerInvariant() is ".elf" or ".bin").ToList();
        if (wanted.Count == 0)
        {
            Shell.Toast("Not a payload", "Payloads are .elf or .bin files.", Tone.Warn);
            return;
        }
        Settings.Current.Payloads = wanted.Concat(Settings.Current.Payloads).Distinct(StringComparer.OrdinalIgnoreCase).ToList();
        Settings.Current.Save();
        Draw();
    }

    private void OnAdd(object sender, RoutedEventArgs e)
    {
        var picker = new OpenFileDialog { Filter = "Payloads|*.elf;*.bin", Multiselect = true };
        if (picker.ShowDialog() == true) Add(picker.FileNames);
    }

    private void OnDropPayload(object sender, DragEventArgs e)
    {
        if (e.Data.GetData(DataFormats.FileDrop) is string[] files) Add(files);
    }

    private void OnRemove(object sender, RoutedEventArgs e)
    {
        Settings.Current.Payloads.Remove(((PayloadRow)((FrameworkElement)sender).DataContext).File);
        Settings.Current.Save();
        Draw();
    }

    private void OnSend(object sender, RoutedEventArgs e)
    {
        var row = (PayloadRow)((FrameworkElement)sender).DataContext;
        Shell.Run(sender, async () =>
        {
            bool bin = row.Name.EndsWith(".bin", StringComparison.OrdinalIgnoreCase);
            if (bin && Session.IsPS5) throw new InvalidOperationException("BIN payloads only run on the PS4. The PS5 takes ELF files.");
            await Session.Api.RunPayload(await File.ReadAllBytesAsync(row.File), bin ? 9090 : 9021);
            Shell.Toast("Payload sent", row.Name);
        }, "Could not send " + row.Name);
    }

    private void OnPauseInstall(object sender, RoutedEventArgs e)
    {
        var row = (InstallRow)((FrameworkElement)sender).DataContext;
        Shell.Run(sender, async () =>
        {
            if (row.Paused) await Session.Api.ResumeInstall(row.Id);
            else await Session.Api.PauseInstall(row.Id);
            await LoadInstalls();
        }, row.Paused ? "Could not resume it" : "Could not pause it");
    }

    private async void OnCancelInstall(object sender, RoutedEventArgs e)
    {
        var row = (InstallRow)((FrameworkElement)sender).DataContext;
        if (!await Shell.Ask($"Cancel {row.Name}?", "What was installed so far is dropped.", "Cancel install", true)) return;
        await Shell.Try(async () =>
        {
            await Session.Api.CancelInstall(row.Id);
            await LoadInstalls();
        }, "Could not cancel it");
    }

    private void OnInstall(object sender, RoutedEventArgs e) => Shell.Run(sender, async () =>
    {
        var sources = Packages.Text.Split('\n', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries);
        if (sources.Length == 0) throw new InvalidOperationException("Give a link or a path first.");

        foreach (string source in sources) await Session.Api.InstallPackage(source, overwrite: Overwrite.IsChecked == true);
        Packages.Clear();
        await LoadInstalls();
    }, "Could not install");
}
