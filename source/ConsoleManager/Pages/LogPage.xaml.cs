using System.Collections.Concurrent;
using System.Collections.ObjectModel;
using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Threading;
using Microsoft.Win32;
using NexusFramework;

namespace ConsoleManager.Pages;

public partial class LogPage : UserControl, IPage
{
    private const int Most = 5000;
    private const string NexusLog = "/data/NexusFramework/log.txt";

    private readonly ConcurrentQueue<string> arrived = new();
    private readonly List<string> all = [];
    private readonly ObservableCollection<string> shown = [];
    private readonly DispatcherTimer timer = new() { Interval = TimeSpan.FromMilliseconds(200) };
    private CancellationTokenSource? stop;

    public LogPage()
    {
        InitializeComponent();
        Lines.ItemsSource = shown;
        timer.Tick += (_, _) => Take();
    }

    public async Task Show()
    {
        stop?.Cancel();
        var source = stop = new CancellationTokenSource();
        timer.Start();
        State.Text = "Kernel log";

        try
        {
            await Library.ReadKernelLog(Session.Current.Api.Target.IP, arrived.Enqueue, source.Token);
        }
        finally
        {
            if (stop == source) State.Text = "Kernel log, stopped";
        }
    }

    public void Hide()
    {
        stop?.Cancel();
        stop = null;
        timer.Stop();
    }

    private bool Wanted(string line) => line.Contains(Filter.Text.Trim(), StringComparison.OrdinalIgnoreCase);

    private void Take()
    {
        bool added = false;
        while (arrived.TryDequeue(out string? line))
        {
            line = line.TrimEnd();
            if (line.Length == 0) continue;
            all.Add(line);
            if (!Wanted(line)) continue;
            shown.Add(line);
            added = true;
        }
        if (all.Count > Most) all.RemoveRange(0, all.Count - Most);
        while (shown.Count > Most) shown.RemoveAt(0);
        if (added && Follow.IsChecked == true) Lines.ScrollIntoView(shown[^1]);
    }

    private void OnWrite(object sender, RoutedEventArgs e) => Shell.Run(sender, async () =>
    {
        if (Line.Text.Trim().Length == 0) return;
        await Session.Current.Api.LogMessage(Line.Text.Trim());
        Line.Clear();
    }, "Could not write to the log");

    private void OnLineKey(object sender, KeyEventArgs e)
    {
        if (e.Key == Key.Enter) OnWrite(sender, e);
    }

    private void OnNexusLog(object sender, RoutedEventArgs e) => Shell.Run(sender, async () =>
    {
        byte[] data = await Session.Current.Api.ReadFile(NexusLog);
        var box = new TextBox
        {
            Text = System.Text.Encoding.UTF8.GetString(data), IsReadOnly = true, Style = Ui.Style("Area"), TextWrapping = TextWrapping.NoWrap,
            HorizontalScrollBarVisibility = ScrollBarVisibility.Auto, FontFamily = (System.Windows.Media.FontFamily)FindResource("Mono"), FontSize = 12
        };
        var save = Ui.Button("Save", async () =>
        {
            var picker = new SaveFileDialog { FileName = "log.txt", Filter = "Text|*.txt" };
            if (picker.ShowDialog() == true) await File.WriteAllBytesAsync(picker.FileName, data);
        }, "Could not save the log");
        save.HorizontalAlignment = HorizontalAlignment.Right;
        Shell.Sheet("NexusFramework log", Ui.Filled(Ui.Text(NexusLog), box, save), 960, 640);
        box.ScrollToEnd();
    }, "Could not read the log");

    private void OnFilter(object sender, TextChangedEventArgs e)
    {
        shown.Clear();
        foreach (string line in all.Where(Wanted)) shown.Add(line);
        if (shown.Count > 0) Lines.ScrollIntoView(shown[^1]);
    }

    private void OnClear(object sender, RoutedEventArgs e)
    {
        all.Clear();
        shown.Clear();
    }

    private void OnSave(object sender, RoutedEventArgs e)
    {
        var picker = new SaveFileDialog { FileName = $"klog {DateTime.Now:yyyy-MM-dd HH-mm}.txt", Filter = "Text|*.txt" };
        if (picker.ShowDialog() == true)
            Shell.Run(sender, () => File.WriteAllLinesAsync(picker.FileName, shown.ToArray()), "Could not save the log");
    }

    private void OnKey(object sender, KeyEventArgs e)
    {
        if (e.Key != Key.C || Keyboard.Modifiers != ModifierKeys.Control || Lines.SelectedItems.Count == 0) return;
        Shell.Copy(string.Join(Environment.NewLine, Lines.SelectedItems.Cast<string>()), "Lines");
        e.Handled = true;
    }
}
