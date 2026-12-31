using System.Net.Http;
using System.Windows.Threading;
using NexusFramework;
using static NexusFramework.Definitions;

namespace ConsoleManager;

public sealed class Watch(int pid, ulong address, int type, string label)
{
    public int Pid => pid;
    public ulong Address => address;
    public int Type => type;
    public string Label { get; set; } = label;
    public string Value { get; set; } = "…";
    public byte[]? Frozen { get; set; }
}

public sealed class Watches
{
    private readonly DispatcherTimer timer = new() { Interval = TimeSpan.FromMilliseconds(500) };
    private bool busy;

    public static Watches Current { get; } = new();

    private Watches()
    {
        timer.Tick += async (_, _) => await Refresh();
        Session.Current.Changed += () =>
        {
            if (Session.Current.Connected) return;
            List.Clear();
            timer.Stop();
            Changed?.Invoke();
        };
    }

    public event Action? Changed;
    public List<Watch> List { get; } = [];

    public void Add(Watch watch)
    {
        if (List.Any(w => w.Pid == watch.Pid && w.Address == watch.Address && w.Type == watch.Type)) return;
        List.Add(watch);
        timer.Start();
        Changed?.Invoke();
    }

    public void Remove(Watch watch)
    {
        List.Remove(watch);
        if (List.Count == 0) timer.Stop();
        Changed?.Invoke();
    }

    public async Task Set(Watch watch, byte[] bytes)
    {
        await Session.Current.Api.WriteMemory(watch.Address, bytes, ProcessTarget.Pid(watch.Pid));
        if (watch.Frozen != null) watch.Frozen = bytes;
    }

    public async Task Freeze(Watch watch)
    {
        if (watch.Frozen != null) watch.Frozen = null;
        else
        {
            byte[] now = await Session.Current.Api.ReadMemoryPartial(watch.Address, (uint)Values.Types[watch.Type].Size, ProcessTarget.Pid(watch.Pid));
            watch.Frozen = Values.Types[watch.Type].Type == ScanValueType.String && Array.IndexOf(now, (byte)0) is var end and >= 0 ? now[..(end + 1)] : now;
        }
        Changed?.Invoke();
    }

    private async Task Refresh()
    {
        if (busy || !Session.Current.Connected || List.Count == 0) return;
        busy = true;
        var api = Session.Current.Api;

        foreach (var group in List.ToList().GroupBy(w => w.Pid))
        {
            var process = ProcessTarget.Pid(group.Key);
            var watches = group.ToList();
            try
            {
                var frozen = watches.Where(w => w.Frozen is { Length: > 0 }).Select(w => new MemoryWrite(w.Address, w.Frozen!)).ToList();
                if (frozen.Count > 0) await api.WriteMemoryBatch(frozen, process);

                var read = await api.ReadMemoryBatch(watches.Select(w => new MemoryRange(w.Address, (uint)Values.Types[w.Type].Size)), process);
                for (int i = 0; i < watches.Count; i++)
                    watches[i].Value = read[i] is { } data ? Values.Show(Values.Types[watches[i].Type].Type, data) : "unreadable";
            }
            catch (Exception ex) when (ex is NexusFrameworkException or HttpRequestException or OperationCanceledException)
            {
                foreach (var watch in watches) (watch.Value, watch.Frozen) = ("gone", null);
            }
        }
        busy = false;
        Changed?.Invoke();
    }
}
