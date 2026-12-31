using System.Windows;
using System.Windows.Controls;
using System.Windows.Data;
using System.Windows.Input;

namespace ConsoleManager;

public static class Ui
{
    public const double Gap = 12;

    public static Style Style(string name) => (Style)Application.Current.FindResource(name);

    public static TextBlock Text(string text, string style = "Quiet", Thickness margin = default)
        => new() { Text = text, Style = Style(style), Margin = margin };

    public static Button Button(string text, Func<Task> work, string failed, string style = "")
    {
        var button = new Button { Content = text };
        if (style.Length > 0) button.Style = Style(style);
        button.Click += (_, _) => Shell.Run(button, work, failed);
        return button;
    }

    public static Button Icon(string glyph, string tip, Func<Task> work, string failed)
    {
        var button = Button(glyph, work, failed, "Icon");
        button.ToolTip = tip;
        return button;
    }

    public static TextBox Box(string hint, string value = "", bool mono = false, Action? enter = null)
    {
        var box = new TextBox { Tag = hint, Text = value };
        if (mono) box.FontFamily = (System.Windows.Media.FontFamily)Application.Current.FindResource("Mono");
        if (enter != null) box.KeyDown += (_, e) =>
        {
            if (e.Key != Key.Enter) return;
            e.Handled = true;
            enter();
        };
        return box;
    }

    public static ComboBox Pick(IEnumerable<string> choices, int selected = 0)
        => new() { ItemsSource = choices.ToList(), SelectedIndex = selected };

    public static StackPanel Stack(params UIElement[] parts)
    {
        var stack = new StackPanel();
        foreach (var part in parts)
        {
            if (stack.Children.Count > 0 && part is FrameworkElement { Margin: { Top: 0 } margin } element)
                element.Margin = new Thickness(margin.Left, 9, margin.Right, margin.Bottom);
            stack.Children.Add(part);
        }
        return stack;
    }

    public static WrapPanel Wrap(params UIElement[] parts)
    {
        var wrap = new WrapPanel();
        foreach (var part in parts)
        {
            ((FrameworkElement)part).Margin = new Thickness(0, 0, 6, 6);
            wrap.Children.Add(part);
        }
        return wrap;
    }

    public static Grid Line(params UIElement[] parts)
    {
        var grid = new Grid();
        foreach (var part in parts)
        {
            int at = grid.Children.Count;
            bool wide = part is TextBox or ComboBox or TextBlock { TextTrimming: not TextTrimming.None };
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = wide && double.IsNaN(((FrameworkElement)part).Width) ? new GridLength(1, GridUnitType.Star) : GridLength.Auto });
            if (at > 0) ((FrameworkElement)part).Margin = new Thickness(8, 0, 0, 0);
            if (part is TextBlock or CheckBox) ((FrameworkElement)part).VerticalAlignment = VerticalAlignment.Center;
            Grid.SetColumn(part, at);
            grid.Children.Add(part);
        }
        return grid;
    }

    public static StackPanel Labelled(string label, UIElement part)
    {
        var stack = new StackPanel();
        stack.Children.Add(Text(label, "Label", new Thickness(0, 0, 0, 5)));
        stack.Children.Add(part);
        return stack;
    }

    public static DockPanel Filled(UIElement top, UIElement body, UIElement? bottom = null)
    {
        var dock = new DockPanel();
        DockPanel.SetDock(top, Dock.Top);
        dock.Children.Add(top);
        if (bottom != null)
        {
            DockPanel.SetDock(bottom, Dock.Bottom);
            if (bottom is FrameworkElement { Margin.Top: 0 } low) low.Margin = new Thickness(0, 10, 0, 0);
            dock.Children.Add(bottom);
        }
        if (body is FrameworkElement { Margin.Top: 0 } main) main.Margin = new Thickness(0, 10, 0, 0);
        dock.Children.Add(body);
        return dock;
    }

    public static Border Card(string title, string note, UIElement body, params UIElement[] actions)
    {
        var card = new Border { Style = Style("Card") };
        if (title.Length == 0)
        {
            card.Child = body;
            return card;
        }

        var head = new DockPanel();
        var side = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center };
        foreach (var action in actions)
        {
            if (side.Children.Count > 0) ((FrameworkElement)action).Margin = new Thickness(6, 0, 0, 0);
            side.Children.Add(action);
        }
        DockPanel.SetDock(side, Dock.Right);
        head.Children.Add(side);

        var words = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
        words.Children.Add(Text(title, "Heading"));
        if (note.Length > 0) words.Children.Add(Text(note));
        head.Children.Add(words);

        card.Child = Filled(head, body);
        return card;
    }

    public static Grid Columns(params (double Share, UIElement Part)[] parts) => Split(parts, true);
    public static Grid Rows(params (double Share, UIElement Part)[] parts) => Split(parts, false);

    private static Grid Split((double Share, UIElement Part)[] parts, bool across)
    {
        var grid = new Grid();
        foreach (var (share, part) in parts)
        {
            if (grid.Children.Count > 0) Add(new GridLength(Gap));
            int at = Add(share > 0 ? new GridLength(share, GridUnitType.Star) : GridLength.Auto);
            if (across) Grid.SetColumn(part, at);
            else Grid.SetRow(part, at);
            grid.Children.Add(part);
        }
        return grid;

        int Add(GridLength size)
        {
            if (across) grid.ColumnDefinitions.Add(new ColumnDefinition { Width = size });
            else grid.RowDefinitions.Add(new RowDefinition { Height = size });
            return (across ? grid.ColumnDefinitions.Count : grid.RowDefinitions.Count) - 1;
        }
    }

    public static ScrollViewer Scroll(UIElement body) => new()
    {
        Content = body,
        VerticalScrollBarVisibility = ScrollBarVisibility.Auto,
        Focusable = false
    };

    public static ScrollViewer AtLeast(double height, FrameworkElement body)
    {
        var scroll = Scroll(body);
        scroll.SizeChanged += (_, e) => body.Height = Math.Max(height, e.NewSize.Height);
        return scroll;
    }

    public static ulong Address(string text)
    {
        text = text.Trim();
        if (text.StartsWith("0x", StringComparison.OrdinalIgnoreCase)) text = text[2..];
        return ulong.TryParse(text, System.Globalization.NumberStyles.HexNumber, null, out ulong address)
            ? address
            : throw new InvalidOperationException("An address is a hex number, such as 0x400000.");
    }

    public static string Hex(ulong value) => $"0x{value:X}";
    public static string Hex(byte[] bytes) => string.Join(" ", bytes.Select(b => b.ToString("X2")));

    public static string Access(NexusFramework.Definitions.MemoryProtection protection)
        => string.Concat("RWX".Select((letter, i) => ((uint)protection & 1u << i) != 0 ? letter : '-'));
}

public sealed class Sections : DockPanel
{
    private readonly List<(RadioButton Tab, UIElement Part, Func<Task>? Shown)> parts = [];
    private readonly ContentControl body = new() { Focusable = false };
    private readonly WrapPanel tabs = new() { Margin = new Thickness(0, 0, 0, 10) };
    private readonly string group = Guid.NewGuid().ToString();

    public Sections()
    {
        SetDock(tabs, Dock.Top);
        Children.Add(tabs);
        Children.Add(body);
    }

    public int Selected => parts.FindIndex(p => p.Tab.IsChecked == true);

    public Sections Add(string title, UIElement part, Func<Task>? shown = null)
    {
        var tab = new RadioButton { Content = title, Style = Ui.Style("Tab"), GroupName = group };
        tab.Checked += async (_, _) =>
        {
            body.Content = part;
            if (shown != null) await Shell.Try(shown, "Could not load " + title.ToLowerInvariant());
        };
        parts.Add((tab, part, shown));
        tabs.Children.Add(tab);
        return this;
    }

    public Sections Start(int index = 0)
    {
        Show(index);
        return this;
    }

    public void Show(int index) => parts[index].Tab.IsChecked = true;

    public Task Reload() => Selected >= 0 && parts[Selected].Shown is { } shown ? shown() : Task.CompletedTask;
}

public sealed class Table<T> : ListView where T : class
{
    private const double RowHeight = 27;

    private sealed record Row(T Item, string[] Cells);

    private readonly Func<T, string>[] read;
    private readonly GridView view = new();
    private List<Row> rows = [];

    public Table(params (string Header, double Width, Func<T, string> Read)[] columns)
    {
        SetResourceReference(StyleProperty, typeof(ListView));
        read = columns.Select(c => c.Read).ToArray();
        SelectionMode = SelectionMode.Single;
        ItemContainerStyle = new Style(typeof(ListViewItem), (Style)Application.Current.FindResource(typeof(ListViewItem)))
        {
            Setters = { new Setter(HeightProperty, RowHeight) }
        };

        for (int i = 0; i < columns.Length; i++)
        {
            var column = new GridViewColumn { Header = columns[i].Header, CellTemplate = Cell(i) };
            if (columns[i].Width > 0) column.Width = columns[i].Width;
            view.Columns.Add(column);
        }
        View = view;

        SizeChanged += (_, e) =>
        {
            double left = e.NewSize.Width - columns.Sum(c => c.Width) - 24;
            int stretch = Array.FindIndex(columns, c => c.Width <= 0);
            if (stretch >= 0) view.Columns[stretch].Width = Math.Max(90, left);
        };
        MouseDoubleClick += (_, e) =>
        {
            if ((e.OriginalSource as FrameworkElement)?.DataContext is Row row) Opened?.Invoke(row.Item);
        };
        ContextMenuOpening += (_, e) =>
        {
            if (Picked == null) e.Handled = true;
            else Opening?.Invoke(Picked);
        };
        KeyDown += (_, e) =>
        {
            if (e.Key != Key.C || Keyboard.Modifiers != ModifierKeys.Control || SelectedItem is not Row row) return;
            Shell.Copy(string.Join("\t", row.Cells), "Row");
            e.Handled = true;
        };
    }

    private static DataTemplate Cell(int index)
    {
        var text = new FrameworkElementFactory(typeof(TextBlock));
        text.SetBinding(TextBlock.TextProperty, new Binding($"Cells[{index}]"));
        text.SetValue(TextBlock.TextTrimmingProperty, TextTrimming.CharacterEllipsis);
        return new DataTemplate { VisualTree = text };
    }

    public event Action<T>? Opened;
    public event Action<T>? Opening;

    public T? Picked => (SelectedItem as Row)?.Item;
    public IEnumerable<T> Shown => rows.Select(r => r.Item);

    public MenuItem Menu(string header, Func<T, Task> work, string failed)
    {
        ContextMenu ??= new ContextMenu();
        var item = new MenuItem { Header = header };
        item.Click += async (_, _) =>
        {
            if (Picked is { } picked) await Shell.Try(() => work(picked), failed);
        };
        ContextMenu.Items.Add(item);
        return item;
    }

    public void Fill(IEnumerable<T> items, Func<T, T, bool>? same = null)
    {
        var before = Picked;
        rows = items.Select(i => new Row(i, read.Select(r => r(i)).ToArray())).ToList();
        ItemsSource = rows;
        if (before != null && same != null) SelectedItem = rows.FirstOrDefault(r => same(r.Item, before));
    }
}
