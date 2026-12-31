using System.Windows;
using System.Windows.Controls;
using NexusFramework;
using static NexusFramework.Definitions;

namespace ConsoleManager;

public sealed class ProcessPicker : ComboBox
{
    private sealed record Choice(int Pid, string Title, string Text)
    {
        public override string ToString() => Text;
    }

    private bool filling;

    public ProcessPicker()
    {
        SetResourceReference(StyleProperty, typeof(ComboBox));
        ToolTip = "Process to work on";
        SelectionChanged += (_, _) =>
        {
            if (!filling) Chosen?.Invoke();
        };
        DropDownOpened += async (_, _) => await Shell.Try(Load, "Could not list the processes");
    }

    public event Action? Chosen;

    public int Pid => (SelectedItem as Choice)?.Pid ?? 0;
    public string TitleId => (SelectedItem as Choice)?.Title ?? "";
    public bool HasProcess => Pid > 0;

    public ProcessTarget Target => HasProcess
        ? ProcessTarget.Pid(Pid)
        : throw new InvalidOperationException("Pick a process, or start a game.");

    public async Task Load() => await Load(0);

    public async Task Load(int wanted)
    {
        var api = Session.Current.Api;
        await api.GetProcessList();
        int before = wanted > 0 ? wanted : Pid;

        var choices = api.ProcessList.Where(p => p.PID > 0 && !IsHome(p))
            .OrderByDescending(p => p.PID == Session.Current.AppPid).ThenByDescending(p => p.TitleId.Length > 0).ThenByDescending(p => p.PID)
            .Select(p => new Choice(p.PID, p.TitleId, p.PID == Session.Current.AppPid ? $"{Session.Current.AppName}  ·  {p.PID}" : $"{p.Exec}  ·  {p.PID}")).ToList();

        filling = true;
        ItemsSource = choices;
        SelectedItem = choices.FirstOrDefault(c => c.Pid == before) ??
                       (Session.Current.GameRunning ? choices.FirstOrDefault(c => c.Pid == Session.Current.AppPid) : null);
        filling = false;
        if (Pid != before || wanted > 0) Chosen?.Invoke();
    }

    public static bool IsHome(ProcessList process) => ShellUI_TIDs.Contains(process.TitleId) || process.Exec.StartsWith("SceShellUI", StringComparison.Ordinal);
}
