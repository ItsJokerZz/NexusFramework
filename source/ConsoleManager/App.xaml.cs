using System.Windows;

namespace ConsoleManager;

public partial class App : Application
{
    protected override void OnStartup(StartupEventArgs e)
    {
        Palette.Apply(Settings.Current.Light, Settings.Current.Accent);

        DispatcherUnhandledException += (_, args) =>
        {
            Shell.Toast("Something went wrong", args.Exception.Message, Tone.Danger);
            args.Handled = true;
        };

        base.OnStartup(e);
    }
}
