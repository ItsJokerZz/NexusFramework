using System.Windows;
using System.Windows.Media;

namespace ConsoleManager;

public static class Palette
{
    public static readonly string[] Accents =
        ["#4F7CFF", "#8B5CFF", "#EC4899", "#F43F5E", "#F97316", "#EAB308", "#22C55E", "#14B8A6"];

    private static readonly (string Name, string Dark, string Light)[] Colors =
    [
        ("Bg", "#0E0F11", "#F3F3F1"),
        ("Field", "#0B0C0E", "#FAFAF9"),
        ("Surface", "#16181B", "#FFFFFF"),
        ("Surface2", "#1E2024", "#F0F0EE"),
        ("Surface3", "#2A2D32", "#E0E1DF"),
        ("Line", "#25282D", "#E2E3E0"),
        ("LineStrong", "#373B42", "#C8CAC6"),
        ("Strong", "#FFFFFF", "#000000"),
        ("Text", "#ECEEF0", "#17191C"),
        ("Text2", "#B6BBC2", "#43484F"),
        ("Muted", "#8A9098", "#686E76"),
        ("Ok", "#35C27F", "#147A4A"),
        ("Warn", "#E9A13B", "#A86B08"),
        ("Danger", "#F2686C", "#BF2A30"),
        ("DangerSoft", "#33191C", "#FBE4E5"),
        ("Shade", "#B0000000", "#66000000"),
    ];

    public static readonly (string Name, string Text)[] Custom =
    [
        ("Bg", "Background"), ("Field", "Sidebar"), ("Surface", "Cards"), ("Surface2", "Raised parts"), ("Line", "Borders"),
        ("Text", "Text"), ("Muted", "Quiet text"), ("Ok", "Good"), ("Warn", "Warning"), ("Danger", "Danger"),
    ];

    public static void Apply(bool light, string accent)
    {
        foreach (var (name, dark, bright) in Colors)
            Set(name, Parse(Settings.Current.Colors.TryGetValue(name, out string? own) ? own : light ? bright : dark));

        Color main = Parse(accent);
        Set("Accent", main);
        Set("AccentHover", Mix(main, System.Windows.Media.Colors.White, 0.14));
        Set("AccentSoft", Color.FromArgb(46, main.R, main.G, main.B));
        Set("OnAccent", 0.299 * main.R + 0.587 * main.G + 0.114 * main.B > 170
            ? System.Windows.Media.Colors.Black
            : System.Windows.Media.Colors.White);
    }

    public static Color Get(string name) => ((SolidColorBrush)Application.Current.Resources[name]).Color;

    private static void Set(string name, Color color)
    {
        var brush = new SolidColorBrush(color);
        brush.Freeze();
        Application.Current.Resources[name] = brush;
    }

    private static Color Parse(string text) => (Color)ColorConverter.ConvertFromString(text);

    private static Color Mix(Color a, Color b, double part) => Color.FromRgb(
        (byte)(a.R + (b.R - a.R) * part), (byte)(a.G + (b.G - a.G) * part), (byte)(a.B + (b.B - a.B) * part));
}
