using System.IO;
using System.Net.Http;
using System.Net.Sockets;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;
using NexusFramework;

namespace ConsoleManager;

public sealed class Session : Observable
{
    private const int FailuresBeforeLost = 3;
    private const int SlowEvery = 5, AppEvery = 2;
    public const int HistoryLength = 150;

    private readonly DispatcherTimer timer = new() { Interval = TimeSpan.FromSeconds(2) };
    private int failures, ticks;
    private bool polling;

    public static Session Current { get; } = new();

    private Session() => timer.Tick += async (_, _) => await Poll();

    public event Action? Changed;
    public event Action? Updated;

    public Library Api { get; private set; } = new();
    public ConsoleItem? Console { get; private set; }
    public bool Connected { get; private set; }
    public Definitions.SystemStats Stats { get; private set; } = new();
    public List<double> Load { get; } = [];
    public List<double> Cpu { get; } = [];
    public List<double> Soc { get; } = [];
    public string AppName { get; private set; } = "";
    public string AppId { get; private set; } = "";
    public int AppPid { get; private set; }
    public ImageSource? AppIcon { get; private set; }

    public bool Debugging { get; set; }
    public bool IsPS5 => Console?.Type == "PS5";
    public bool GameRunning => AppId.Length > 0 && !Definitions.ShellUI_TIDs.Contains(AppId);

    public async Task Connect(ConsoleItem console)
    {
        Drop();
        Console = console;

        var api = new Library();
        await api.Connect(console.Saved.IP);
        await api.GetTargetInfo();

        Api = api;
        Connected = true;
        failures = ticks = 0;
        console.Presence = Presence.Nexus;

        Changed?.Invoke();
        await Poll();
        timer.Start();
    }

    public void Select(ConsoleItem? console)
    {
        Drop();
        Console = console;
        Changed?.Invoke();
    }

    public async Task StopDebugging()
    {
        if (!Debugging) return;
        await Api.DetachDebugger();
        Debugging = false;
    }

    public async Task Disconnect()
    {
        if (Connected) await StopDebugging();
        var api = Api;
        bool was = Connected;
        Drop();
        Changed?.Invoke();
        if (was) await api.Disconnect();
    }

    public async Task Restart()
    {
        var console = Console ?? throw new InvalidOperationException("No console is selected.");
        var api = new Library();
        Drop();
        Changed?.Invoke();

        await api.SendPayload(console.Saved.IP);

        for (int i = 0; i < 20; i++)
        {
            await Task.Delay(1000);
            if (await api.IsRunning(console.Saved.IP))
            {
                await Connect(console);
                return;
            }
        }
        throw new IOException("The payload was sent, but NexusFramework did not answer within 20 seconds.");
    }

    public async Task Unload()
    {
        var api = Api;
        Drop();
        Changed?.Invoke();
        await api.Unload();
    }

    private static void Remember(List<double> history, double value)
    {
        history.Add(value);
        if (history.Count > HistoryLength) history.RemoveAt(0);
    }

    private void Drop()
    {
        Load.Clear();
        Cpu.Clear();
        Soc.Clear();
        timer.Stop();
        Connected = Debugging = false;
        Stats = new Definitions.SystemStats();
        AppName = AppId = "";
        AppPid = 0;
        AppIcon = null;
    }

    private async Task Poll()
    {
        if (polling || !Connected) return;
        polling = true;
        var api = Api;

        try
        {
            var stats = await api.GetSystemStats();
            if (ticks % SlowEvery == 0) await api.GetTargetInfo();
            if (ticks++ % AppEvery == 0)
            {
                await api.GetProcessInfo(memoryMaps: false);
                if (api == Api) await ReadApp(api);
            }
            if (api != Api || !Connected) return;

            Stats = stats;
            Remember(Load, stats.CpuAverage);
            Remember(Cpu, stats.CpuTemp);
            Remember(Soc, stats.SocTemp);
            failures = 0;
            Updated?.Invoke();
        }
        catch (Exception ex) when (ex is HttpRequestException or SocketException or IOException or
                                   OperationCanceledException or NexusFrameworkException)
        {
            if (api != Api || !Connected || ++failures < FailuresBeforeLost) return;

            string name = Console?.Name ?? "The console";
            Drop();
            if (Console != null) Console.Presence = Presence.Unknown;
            Changed?.Invoke();
            Shell.Toast("Connection lost", name + " stopped answering.", Tone.Warn);
        }
        finally
        {
            polling = false;
        }
    }

    private async Task ReadApp(Library api)
    {
        var app = api.Process;
        AppPid = app.PID;
        AppName = app.Name;
        if (AppId == app.TitleID) return;

        AppId = app.TitleID;
        AppIcon = GameRunning ? await Icon(api, AppId) : null;
    }

    public static async Task<ImageSource?> Icon(Library api, string titleId, int width = 256)
    {
        try
        {
            byte[] data = await api.GetAppIcon(titleId);
            if (data.Length == 0) return null;

            var image = new BitmapImage();
            image.BeginInit();
            image.CacheOption = BitmapCacheOption.OnLoad;
            image.DecodePixelWidth = width;
            image.StreamSource = new MemoryStream(data);
            image.EndInit();
            image.Freeze();
            return image;
        }
        catch (Exception ex) when (ex is NexusFrameworkException or HttpRequestException or OperationCanceledException or
                                   NotSupportedException or FileFormatException or IOException)
        {
            return null;
        }
    }
}
