using System.IO;
using System.Text;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using NexusFramework;

namespace ConsoleManager;

public static class FileViewer
{
    private const ulong MostText = 2 * 1024 * 1024, MostPicture = 32 * 1024 * 1024;

    private static Library Api => Session.Current.Api;

    public static async Task Open(Definitions.FileEntry file, Func<Task> saved)
    {
        string kind = Path.GetExtension(file.Name).ToLowerInvariant();
        if (kind is ".png" or ".jpg" or ".jpeg" or ".bmp" or ".gif" && file.Size <= MostPicture)
        {
            Picture(file, await Api.ReadFile(file.Path));
            return;
        }

        byte[] data = file.Size <= MostText ? await Api.ReadFile(file.Path) : [];
        if (file.Size <= MostText && IsText(data)) Text(file, data, saved);
        else Bytes(file);
    }

    private static bool IsText(byte[] data) => !data.Contains((byte)0) && data.Count(b => b < 9 || b is > 13 and < 32) * 50 <= data.Length;

    private static void Picture(Definitions.FileEntry file, byte[] data)
    {
        var image = new BitmapImage();
        image.BeginInit();
        image.CacheOption = BitmapCacheOption.OnLoad;
        image.StreamSource = new MemoryStream(data);
        image.EndInit();
        var note = Ui.Text($"{image.PixelWidth} × {image.PixelHeight}, {Shell.Size(file.Size)}");
        Shell.Sheet(file.Name, Ui.Filled(note, new Image { Source = image, StretchDirection = StretchDirection.DownOnly }), 860, 640);
    }

    private static void Text(Definitions.FileEntry file, byte[] data, Func<Task> saved)
    {
        string text = new UTF8Encoding(false).GetString(data);
        bool windows = text.Contains("\r\n");
        var box = new TextBox
        {
            Text = text, Style = Ui.Style("Area"), FontFamily = (FontFamily)Application.Current.FindResource("Mono"), FontSize = 12.5,
            TextWrapping = TextWrapping.NoWrap, HorizontalScrollBarVisibility = ScrollBarVisibility.Auto, AcceptsTab = true
        };
        var bytes = new Button { Content = "View bytes" };
        bytes.Click += (_, _) => Bytes(file);
        var save = Ui.Button("Save", async () =>
        {
            string wanted = box.Text.Replace("\r\n", "\n");
            await Write(file.Path, new UTF8Encoding(false).GetBytes(windows ? wanted.Replace("\n", "\r\n") : wanted));
            Shell.Toast("Saved", file.Path);
            await saved();
        }, "Could not save it", "Primary");
        Shell.Sheet(file.Name, Ui.Filled(Ui.Text(file.Path), box, Ui.Line(new TextBlock { TextTrimming = TextTrimming.CharacterEllipsis }, bytes, save)), 900, 660);
    }

    private static void Bytes(Definitions.FileEntry file)
    {
        var editor = new HexEditor(async (at, length) => at < file.Size ? await Api.ReadFile(file.Path, at, Math.Min((ulong)length, file.Size - at)) : [],
            (_, _) => throw new InvalidOperationException("Bytes of a file can be viewed here, not changed."));
        Shell.Sheet(file.Name, Ui.Filled(Ui.Text($"{file.Path}   ·   {Shell.Size(file.Size)}"), editor), 900, 660);
        _ = Shell.Try(() => editor.Go(0), "Could not read the file");
    }

    public static async Task Write(string path, byte[] data)
    {
        string local = Path.Combine(Path.GetTempPath(), Path.GetRandomFileName());
        await File.WriteAllBytesAsync(local, data);
        try
        {
            await Api.UploadFile(local, path);
        }
        finally
        {
            File.Delete(local);
        }
    }
}
