using System.IO;
using System.Text.Json;

namespace ConsoleManager;

public sealed class Settings
{
    public static readonly string Folder = Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "NexusFramework");

    private static readonly string FilePath = Path.Combine(Folder, "manager.json");
    private static readonly JsonSerializerOptions Format = new() { WriteIndented = true };

    public static Settings Current { get; } = Load();

    public bool Light { get; set; }
    public string Accent { get; set; } = "#4F7CFF";
    public Dictionary<string, string> Colors { get; set; } = [];
    public bool HidePrivate { get; set; }
    public string DefaultConsole { get; set; } = "";
    public string LastConsole { get; set; } = "";
    public List<string> Payloads { get; set; } = [];
    public double Width { get; set; } = 1280;
    public double Height { get; set; } = 820;
    public bool Maximized { get; set; }

    public void Save()
    {
        Directory.CreateDirectory(Folder);
        File.WriteAllText(FilePath, JsonSerializer.Serialize(this, Format));
    }

    private static Settings Load()
    {
        try
        {
            return JsonSerializer.Deserialize<Settings>(File.ReadAllText(FilePath)) ?? new Settings();
        }
        catch (Exception ex) when (ex is IOException or JsonException or UnauthorizedAccessException)
        {
            return new Settings();
        }
    }
}
