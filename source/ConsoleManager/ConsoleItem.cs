using NexusFramework;

namespace ConsoleManager;

public enum Presence { Unknown, Off, Resting, On, Nexus }

public sealed class ConsoleItem(SavedConsole saved, bool isSaved) : Observable
{
    private Presence presence;
    private bool isSaved = isSaved;

    public SavedConsole Saved { get; } = saved;
    public int Missed { get; set; }

    public string Name => Saved.Name.Length > 0 ? Saved.Name : Saved.IP;
    public string Type => Saved.Type;
    public bool IsDefault => Settings.Current.DefaultConsole == Saved.IP;

    public string Text => (Settings.Current.HidePrivate ? "Address hidden" : Saved.IP) + (IsDefault ? "  ·  default" : "");

    public bool IsSaved
    {
        get => isSaved;
        set
        {
            if (!Set(ref isSaved, value)) return;
            Raise(nameof(Section));
        }
    }

    public string Section => isSaved ? "Saved" : "Found on the network";

    public Presence Presence
    {
        get => presence;
        set
        {
            if (Set(ref presence, value))
                Raise(nameof(Status));
        }
    }

    public string Status => presence switch
    {
        Presence.Off => "Not found",
        Presence.Resting => "Rest mode",
        Presence.On => "On, Nexus not running",
        Presence.Nexus => "Nexus running",
        _ => "Checking",
    };

    public void Refresh() => Raise(null);
}
