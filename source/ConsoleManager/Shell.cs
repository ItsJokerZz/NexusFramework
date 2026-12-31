using System.Windows;
using System.Windows.Controls;
using NexusFramework;

namespace ConsoleManager;

public enum Tone { Ok, Warn, Danger }

public sealed record Field(string Label, string Value = "", string Hint = "", string[]? Choices = null, bool Lines = false);

public static class Shell
{
    private static MainWindow Window => (MainWindow)Application.Current.MainWindow;

    public static void Toast(string title, string text = "", Tone tone = Tone.Ok) => Window.ShowToast(title, text, tone);

    public static async Task<bool> Ask(string title, string text, string action, bool danger = false)
        => await Window.ShowDialog(title, text, action, danger, []) != null;

    public static Task<string[]?> Prompt(string title, string text, string action, params Field[] fields)
        => Window.ShowDialog(title, text, action, false, fields);

    public static void Sheet(string title, UIElement body, double width = 620, double height = double.NaN) => Window.OpenSheet(title, body, width, height);
    public static void CloseSheet() => Window.CloseSheet();
    public static T Open<T>(string title) where T : UserControl => Window.Open<T>(title);

    public static async void ViewMemory(int pid, ulong address)
        => await Try(() => Open<Pages.MemoryPage>("Memory").View(pid, address), "Could not read");

    public static async Task<bool> Try(Func<Task> work, string failed)
    {
        try
        {
            await work();
            return true;
        }
        catch (OperationCanceledException)
        {
            return false;
        }
        catch (Exception ex)
        {
            Toast(failed, Explain(ex), Tone.Danger);
            return false;
        }
    }

    public static async void Run(object sender, Func<Task> work, string failed)
    {
        var control = sender as Control;
        if (control != null) control.IsEnabled = false;
        await Try(work, failed);
        if (control != null) control.IsEnabled = true;
    }

    public static string Explain(Exception ex) => ex is NexusApiException { Detail.Length: > 0 } api ? api.Detail : ex.Message;

    public static void Copy(string text, string what)
    {
        try
        {
            Clipboard.SetText(text);
            Toast(what + " copied");
        }
        catch (System.Runtime.InteropServices.ExternalException)
        {
            Toast("Could not copy", "Another program is using the clipboard.", Tone.Warn);
        }
    }

    public static string Count(int count, string what) => $"{count:N0} {what}{(count == 1 ? "" : "s")}";

    public static string Size(ulong bytes)
    {
        string[] units = ["B", "KB", "MB", "GB", "TB"];
        double value = bytes;
        int unit = 0;
        for (; value >= 1024 && unit < units.Length - 1; unit++) value /= 1024;
        return unit == 0 ? $"{bytes} B" : $"{value:0.#} {units[unit]}";
    }
}
