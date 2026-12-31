using System.Globalization;
using System.Windows;
using System.Windows.Media;

namespace ConsoleManager;

public sealed record Line(string Name, string Brush, IReadOnlyList<double> Values);

public sealed class Graph : FrameworkElement
{
    private const double LabelWidth = 40;

    private Line[] lines = [];
    private double low, high = 100;
    private string unit = "%";

    public void Set(double from, double to, string suffix, params Line[] wanted)
    {
        (low, high, unit, lines) = (from, to, suffix, wanted);
        InvalidateVisual();
    }

    private static Brush Find(string name) => (Brush)Application.Current.FindResource(name);

    private FormattedText Text(string text, string brush) => new(text, CultureInfo.CurrentCulture, FlowDirection.LeftToRight,
        new Typeface("Segoe UI"), 11, Find(brush), VisualTreeHelper.GetDpi(this).PixelsPerDip);

    protected override void OnRender(DrawingContext draw)
    {
        double width = ActualWidth - LabelWidth, height = ActualHeight - 16;
        if (width < 40 || height < 20) return;

        double Y(double value) => 8 + height * (1 - (Math.Clamp(value, low, high) - low) / (high - low));

        var grid = new Pen(Find("Line"), 1);
        int steps = height > 110 ? 4 : 2;
        for (int i = 0; i <= steps; i++)
        {
            double value = low + (high - low) * i / steps, y = Math.Round(Y(value)) + 0.5;
            draw.DrawLine(grid, new Point(LabelWidth, y), new Point(LabelWidth + width, y));
            var label = Text(value.ToString("0") + unit, "Muted");
            draw.DrawText(label, new Point(LabelWidth - 8 - label.Width, y - label.Height / 2));
        }

        foreach (var line in lines)
        {
            if (line.Values.Count == 0) continue;
            double step = width / (Session.HistoryLength - 1), start = LabelWidth + width - step * (line.Values.Count - 1);
            var points = line.Values.Select((v, i) => new Point(start + i * step, Y(v))).ToArray();
            var shape = new StreamGeometry();
            using (var pen = shape.Open())
            {
                pen.BeginFigure(points[0], false, false);
                pen.PolyLineTo(points, true, true);
            }
            draw.DrawGeometry(null, new Pen(Find(line.Brush), 2) { LineJoin = PenLineJoin.Round }, shape);
            draw.DrawEllipse(Find(line.Brush), null, points[^1], 3, 3);
        }
    }
}
