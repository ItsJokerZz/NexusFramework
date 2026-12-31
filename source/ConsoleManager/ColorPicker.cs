using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Shapes;

namespace ConsoleManager;

public sealed class ColorPicker : StackPanel
{
    private const double Wide = 320, Tall = 190, Strip = 20;

    private readonly Canvas field = new() { Width = Wide, Height = Tall, ClipToBounds = true, Cursor = Cursors.Cross };
    private readonly Canvas hues = new() { Width = Wide, Height = Strip, Margin = new Thickness(0, 12, 0, 0), Cursor = Cursors.Cross };
    private readonly Rectangle pure = new() { Width = Wide, Height = Tall };
    private readonly Ellipse spot = new() { Width = 14, Height = 14, Stroke = Brushes.White, StrokeThickness = 2.5 };
    private readonly Rectangle mark = new() { Width = 5, Height = Strip, Fill = Brushes.White, Stroke = Brushes.Black, StrokeThickness = 0.6, RadiusX = 2, RadiusY = 2 };
    private readonly Border sample = new() { Width = 36, Height = 34, CornerRadius = new CornerRadius(7) };
    private readonly TextBox text;
    private double hue, saturation, brightness;

    public ColorPicker(string color)
    {
        field.Children.Add(pure);
        field.Children.Add(Shade(Colors.White, Color.FromArgb(0, 255, 255, 255), 0));
        field.Children.Add(Shade(Color.FromArgb(0, 0, 0, 0), Colors.Black, 90));
        field.Children.Add(spot);

        var rainbow = new LinearGradientBrush { EndPoint = new Point(1, 0) };
        for (int i = 0; i <= 6; i++) rainbow.GradientStops.Add(new GradientStop(From(i * 60, 1, 1), i / 6.0));
        hues.Children.Add(new Rectangle { Width = Wide, Height = Strip, Fill = rainbow, RadiusX = 5, RadiusY = 5 });
        hues.Children.Add(mark);

        Drag(field, p => (saturation, brightness) = (p.X, 1 - p.Y));
        Drag(hues, p => hue = Math.Min(p.X * 360, 359.9));

        text = Ui.Box("#RRGGBB", mono: true);
        text.TextChanged += (_, _) =>
        {
            if (!text.IsKeyboardFocused || !Read(text.Text)) return;
            Draw();
        };
        var line = Ui.Line(sample, text);
        line.Margin = new Thickness(0, 14, 0, 0);
        Children.Add(field);
        Children.Add(hues);
        Children.Add(line);
        Width = Wide;

        Read(color);
        Draw();
        text.Text = Value;
    }

    public event Action<string>? Changed;

    public string Value
    {
        get
        {
            var color = From(hue, saturation, brightness);
            return $"#{color.R:X2}{color.G:X2}{color.B:X2}";
        }
    }

    private static Rectangle Shade(Color from, Color to, double angle) => new() { Width = Wide, Height = Tall, Fill = new LinearGradientBrush(from, to, angle) };

    private void Drag(Canvas area, Action<Point> take)
    {
        void Move(MouseEventArgs e)
        {
            var at = e.GetPosition(area);
            take(new Point(Math.Clamp(at.X / area.Width, 0, 1), Math.Clamp(at.Y / area.Height, 0, 1)));
            Draw();
            text.Text = Value;
        }
        area.MouseLeftButtonDown += (_, e) => { area.CaptureMouse(); Move(e); };
        area.MouseMove += (_, e) => { if (area.IsMouseCaptured) Move(e); };
        area.MouseLeftButtonUp += (_, _) => area.ReleaseMouseCapture();
    }

    private bool Read(string value)
    {
        value = value.Trim().TrimStart('#');
        if (value.Length != 6 || !int.TryParse(value, System.Globalization.NumberStyles.HexNumber, null, out int rgb)) return false;

        double r = (rgb >> 16) / 255.0, g = (rgb >> 8 & 255) / 255.0, b = (rgb & 255) / 255.0;
        double most = Math.Max(r, Math.Max(g, b)), spread = most - Math.Min(r, Math.Min(g, b));
        brightness = most;
        saturation = most > 0 ? spread / most : 0;
        if (spread > 0)
            hue = (60 * (most == r ? (g - b) / spread : most == g ? (b - r) / spread + 2 : (r - g) / spread + 4) + 360) % 360;
        return true;
    }

    private static Color From(double hue, double saturation, double brightness)
    {
        byte Part(double shift)
        {
            double k = (shift + hue / 60) % 6;
            return (byte)Math.Round(255 * (brightness - brightness * saturation * Math.Max(0, Math.Min(Math.Min(k, 4 - k), 1))));
        }
        return Color.FromRgb(Part(5), Part(3), Part(1));
    }

    private void Draw()
    {
        pure.Fill = new SolidColorBrush(From(hue, 1, 1));
        sample.Background = new SolidColorBrush(From(hue, saturation, brightness));
        spot.Fill = sample.Background;
        Canvas.SetLeft(spot, saturation * Wide - 7);
        Canvas.SetTop(spot, (1 - brightness) * Tall - 7);
        Canvas.SetLeft(mark, hue / 360 * Wide - 2.5);
        Changed?.Invoke(Value);
    }
}
