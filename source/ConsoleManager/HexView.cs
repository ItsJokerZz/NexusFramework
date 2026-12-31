using System.Globalization;
using System.Text;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Threading;
using static NexusFramework.Definitions;

namespace ConsoleManager;

public sealed class HexView : FrameworkElement
{
    private const double Size = 12.5, RowHeight = 20;

    private readonly Typeface face = new((FontFamily)Application.Current.FindResource("Mono"), FontStyles.Normal, FontWeights.Normal, FontStretches.Normal);
    private readonly Dictionary<int, byte> edits = [];
    private byte[] data = [];
    private byte[] previous = [];
    private int cursor;
    private bool low;

    public HexView()
    {
        Focusable = true;
        ClipToBounds = true;
        FocusVisualStyle = null;
        Cursor = Cursors.IBeam;
    }

    public event Action? Changed;
    public event Action? Resized;
    public event Action<int>? Turned;

    public ulong Address { get; private set; }
    public int Columns { get; private set; } = 16;
    public int Rows { get; private set; } = 16;
    public int Length => Columns * Rows;
    public ulong Selected => Address + (ulong)cursor;
    public IReadOnlyDictionary<int, byte> Edits => edits;
    public ReadOnlySpan<byte> At => cursor < data.Length ? Merged().AsSpan(cursor) : [];

    private int AddressWidth => Address > 0xFFFFFFFFFF ? 20 : 14;
    private double Letter => Draw("0", "Text").WidthIncludingTrailingWhitespace;

    public void Set(ulong address, byte[] bytes)
    {
        previous = address == Address && bytes.Length == data.Length ? data : [];
        if (address != Address)
        {
            edits.Clear();
            cursor = 0;
        }
        (Address, data, low) = (address, bytes, false);
        Redraw();
    }

    public void Select(ulong address)
    {
        if (address < Address || address >= Address + (ulong)Length) return;
        cursor = (int)(address - Address);
        low = false;
        Redraw();
    }

    public void Revert()
    {
        edits.Clear();
        Redraw();
    }

    private byte[] Merged()
    {
        byte[] all = (byte[])data.Clone();
        foreach (var (at, value) in edits) if (at < all.Length) all[at] = value;
        return all;
    }

    private void Redraw()
    {
        InvalidateVisual();
        Changed?.Invoke();
    }

    private FormattedText Draw(string text, string brush) => new(text, CultureInfo.InvariantCulture, FlowDirection.LeftToRight, face, Size,
        (Brush)Application.Current.FindResource(brush), null, TextFormattingMode.Display, VisualTreeHelper.GetDpi(this).PixelsPerDip);

    private int HexColumn(int column) => AddressWidth + column * 3 + (column >= 8 ? 1 : 0);
    private int TextColumn(int column) => HexColumn(Columns) + 1 + column;

    protected override void OnRender(DrawingContext context)
    {
        context.DrawRectangle(Brushes.Transparent, null, new Rect(RenderSize));
        double letter = Letter;
        byte[] shown = Merged();

        for (int row = 0; row < Rows; row++)
        {
            double y = row * RowHeight;
            context.DrawText(Draw((Address + (ulong)(row * Columns)).ToString("X10"), "Muted"), new Point(0, y));

            var plain = new StringBuilder(new string(' ', TextColumn(Columns)));
            for (int column = 0; column < Columns; column++)
            {
                int at = row * Columns + column;
                bool there = at < shown.Length;
                string pair = there ? shown[at].ToString("X2") : "··";
                char sign = there && shown[at] is >= 0x20 and < 0x7F ? (char)shown[at] : '.';

                if (at == cursor)
                {
                    var fill = (Brush)Application.Current.FindResource(IsKeyboardFocused ? "Accent" : "Surface3");
                    context.DrawRoundedRectangle(fill, null, new Rect(HexColumn(column) * letter - 2, y - 1, 2 * letter + 4, RowHeight - 2), 3, 3);
                }
                bool changed = at < previous.Length && there && previous[at] != data[at];
                if (at == cursor || changed || edits.ContainsKey(at))
                {
                    string brush = at == cursor && IsKeyboardFocused ? "OnAccent" : edits.ContainsKey(at) ? "Warn" : changed ? "Ok" : "Text";
                    context.DrawText(Draw(pair, brush), new Point(HexColumn(column) * letter, y));
                }
                else
                {
                    plain[HexColumn(column)] = pair[0];
                    plain[HexColumn(column) + 1] = pair[1];
                }
                plain[TextColumn(column)] = there ? sign : ' ';
            }
            context.DrawText(Draw(plain.ToString(), "Text"), new Point(0, y));
        }
    }

    protected override void OnRenderSizeChanged(SizeChangedInfo info)
    {
        double letter = Letter;
        int columns = info.NewSize.Width >= (AddressWidth + 16 * 4 + 2) * letter ? 16 : 8;
        int rows = Math.Clamp((int)(info.NewSize.Height / RowHeight), 1, 256);
        if (columns == Columns && rows == Rows) return;
        bool more = columns * rows > data.Length;
        (Columns, Rows) = (columns, rows);
        cursor = Math.Min(cursor, Length - 1);
        InvalidateVisual();
        if (more) Resized?.Invoke();
    }

    protected override void OnGotKeyboardFocus(KeyboardFocusChangedEventArgs e) => InvalidateVisual();
    protected override void OnLostKeyboardFocus(KeyboardFocusChangedEventArgs e) => InvalidateVisual();

    protected override void OnMouseDown(MouseButtonEventArgs e)
    {
        Focus();
        var point = e.GetPosition(this);
        double at = point.X / Letter;
        int row = Math.Clamp((int)(point.Y / RowHeight), 0, Rows - 1);
        int column = at >= TextColumn(0) - 0.5
            ? (int)(at - TextColumn(0))
            : Enumerable.Range(0, Columns).LastOrDefault(c => at >= HexColumn(c) - 0.5);
        cursor = row * Columns + Math.Clamp(column, 0, Columns - 1);
        low = false;
        Redraw();
        e.Handled = e.ChangedButton == MouseButton.Left;
    }

    protected override void OnMouseWheel(MouseWheelEventArgs e)
    {
        Turned?.Invoke(e.Delta > 0 ? -4 : 4);
        e.Handled = true;
    }

    protected override void OnKeyDown(KeyEventArgs e)
    {
        int digit = e.Key is >= Key.D0 and <= Key.D9 ? e.Key - Key.D0
            : e.Key is >= Key.NumPad0 and <= Key.NumPad9 ? e.Key - Key.NumPad0
            : e.Key is >= Key.A and <= Key.F ? e.Key - Key.A + 10 : -1;

        if (Keyboard.Modifiers == ModifierKeys.Control && e.Key == Key.C)
            Shell.Copy(Ui.Hex(Selected), "Address");
        else if (Keyboard.Modifiers != ModifierKeys.None) return;
        else if (digit >= 0) Type(digit);
        else if (e.Key == Key.Back) edits.Remove(cursor);
        else if (e.Key == Key.PageDown) Turned?.Invoke(Rows);
        else if (e.Key == Key.PageUp) Turned?.Invoke(-Rows);
        else if (e.Key == Key.Left) Move(-1);
        else if (e.Key == Key.Right) Move(1);
        else if (e.Key == Key.Up) Move(-Columns);
        else if (e.Key == Key.Down) Move(Columns);
        else return;

        e.Handled = true;
        Redraw();
    }

    private void Move(int by)
    {
        low = false;
        int next = cursor + by;
        if (next < 0 || next >= Length) Turned?.Invoke(Math.Sign(by));
        else cursor = next;
    }

    private void Type(int digit)
    {
        if (cursor >= data.Length) return;
        int now = edits.TryGetValue(cursor, out byte typed) ? typed : data[cursor];
        byte value = (byte)(low ? now & 0xF0 | digit : digit << 4 | now & 0x0F);
        if (value == data[cursor]) edits.Remove(cursor);
        else edits[cursor] = value;

        if (low && cursor + 1 < Length) cursor++;
        low = !low;
    }
}

public sealed class HexEditor : DockPanel
{
    private readonly Func<ulong, int, Task<byte[]>> read;
    private readonly Func<ulong, byte[], Task> write;
    private readonly HexView view = new();
    private readonly TextBox address;
    private readonly TextBlock facts = Ui.Text("");
    private readonly ComboBox type = Ui.Pick(Values.Names, 2);
    private readonly TextBox value;
    private readonly StackPanel pending = new() { Orientation = Orientation.Horizontal, Visibility = Visibility.Collapsed };
    private readonly CheckBox live = new() { Content = "Live" };
    private readonly DispatcherTimer timer = new() { Interval = TimeSpan.FromMilliseconds(250) };
    private readonly DispatcherTimer resized = new() { Interval = TimeSpan.FromMilliseconds(250) };
    private bool started, reading;

    public HexEditor(Func<ulong, int, Task<byte[]>> read, Func<ulong, byte[], Task> write, params UIElement[] extra)
    {
        (this.read, this.write) = (read, write);
        address = Ui.Box("Address, 0x...", mono: true, enter: () => _ = Shell.Try(() => Go(Ui.Address(address!.Text)), "Could not read"));
        value = Ui.Box("New value at the picked byte", enter: () => _ = Shell.Try(SetValue, "Could not write"));
        type.Width = 120;

        var top = Ui.Line([address, Ui.Button("Read", () => Go(Ui.Address(address.Text)), "Could not read", "Primary"),
            Ui.Icon("\uE76B", "Previous page", () => Turn(-view.Rows), "Could not read"),
            Ui.Icon("\uE76C", "Next page", () => Turn(view.Rows), "Could not read"),
            Ui.Icon("\uE71B", "Follow the pointer at the picked byte", Follow, "Could not follow it"), live, .. extra]);
        SetDock(top, Dock.Top);
        top.Margin = new Thickness(0, 0, 0, 12);
        Children.Add(top);

        pending.Children.Add(Ui.Button("Revert", () => { view.Revert(); return Task.CompletedTask; }, ""));
        var save = Ui.Button("Write changes", Save, "Could not write", "Primary");
        save.Margin = new Thickness(6, 0, 0, 0);
        pending.Children.Add(save);

        var set = Ui.Line(type, value, Ui.Button("Set", SetValue, "Could not write"), pending);
        SetDock(set, Dock.Bottom);
        Children.Add(set);

        facts.FontFamily = (FontFamily)Application.Current.FindResource("Mono");
        facts.FontSize = 11.5;
        SetDock(facts, Dock.Bottom);
        facts.Margin = new Thickness(0, 8, 0, 10);
        Children.Add(facts);
        Children.Add(view);

        view.Changed += Draw;
        view.Turned += rows => _ = Shell.Try(() => Turn(rows), "Could not read");
        view.Resized += () => { resized.Stop(); resized.Start(); };
        resized.Tick += async (_, _) => { resized.Stop(); if (started && IsVisible) await Quiet(); };
        timer.Tick += async (_, _) => { if (IsVisible && view.Edits.Count == 0) await Quiet(); };
        live.Checked += (_, _) => timer.Start();
        live.Unchecked += (_, _) => timer.Stop();
        Unloaded += (_, _) => { timer.Stop(); live.IsChecked = false; };
    }

    public Func<int, Task<bool>>? Confirm { get; init; }
    public ulong Selected => view.Selected;
    public ulong Address => view.Address;

    public async Task Go(ulong to)
    {
        if (reading) return;
        reading = true;
        try
        {
            await Dispatcher.InvokeAsync(() => { }, DispatcherPriority.Loaded);
            ulong from = to - to % (ulong)view.Columns;
            byte[] data = await read(from, view.Length);
            started = true;
            view.Set(from, data);
            view.Select(to);
            address.Text = Ui.Hex(to);
        }
        finally
        {
            reading = false;
        }
    }

    public Task Reload() => started ? Go(view.Selected) : Task.CompletedTask;

    public void Clear()
    {
        started = false;
        view.Set(0, []);
        address.Text = "";
    }

    private async Task Quiet()
    {
        if (reading) return;
        reading = true;
        try
        {
            ulong at = view.Address;
            byte[] data = await read(at, view.Length);
            if (at == view.Address && view.Edits.Count == 0) view.Set(at, data);
        }
        catch (Exception ex) when (ex is NexusFramework.NexusFrameworkException or System.Net.Http.HttpRequestException or
                                   OperationCanceledException or InvalidOperationException)
        {
            live.IsChecked = false;
        }
        finally
        {
            reading = false;
        }
    }

    private async Task Turn(int rows)
    {
        if (!started) return;
        if (view.Edits.Count > 0) throw new InvalidOperationException("Write or revert the changed bytes first.");
        ulong step = (ulong)(Math.Abs(rows) * view.Columns), at = view.Address;
        ulong picked = view.Selected - at;
        ulong next = rows < 0 ? at > step ? at - step : 0 : at + step;
        byte[] data = await read(next, view.Length);
        view.Set(next, data);
        view.Select(next + picked);
        address.Text = Ui.Hex(next);
    }

    private Task Follow() => view.At.Length >= 8
        ? Go(BitConverter.ToUInt64(view.At[..8]))
        : throw new InvalidOperationException("There are no 8 bytes here to follow.");

    private async Task Save()
    {
        var edits = view.Edits.OrderBy(e => e.Key).ToList();
        if (edits.Count == 0 || Confirm != null && !await Confirm(edits.Count)) return;

        for (int i = 0; i < edits.Count;)
        {
            int start = i++;
            while (i < edits.Count && edits[i].Key == edits[i - 1].Key + 1) i++;
            await write(view.Address + (ulong)edits[start].Key, edits[start..i].Select(e => e.Value).ToArray());
        }
        view.Revert();
        await Reload();
        Shell.Toast("Written", Shell.Count(edits.Count, "byte"));
    }

    private async Task SetValue()
    {
        if (!started) return;
        byte[] bytes = Values.Parse(Values.Types[type.SelectedIndex].Type, value.Text);
        if (Confirm != null && !await Confirm(bytes.Length)) return;
        ulong at = view.Selected;
        await write(at, bytes);
        await Reload();
        Shell.Toast("Written", "At " + Ui.Hex(at));
    }

    private void Draw()
    {
        pending.Visibility = view.Edits.Count > 0 ? Visibility.Visible : Visibility.Collapsed;
        if (view.At.Length == 0)
        {
            facts.Text = "";
            return;
        }
        string Now(ScanValueType kind) => Values.Show(kind, view.At[..Math.Min(8, view.At.Length)]);
        facts.Text = $"{Ui.Hex(view.Selected)}   byte {Now(ScanValueType.U8)}   short {Now(ScanValueType.I16)}   int {Now(ScanValueType.I32)}" +
                     $"   long {Now(ScanValueType.I64)}   float {Now(ScanValueType.F32)}   double {Now(ScanValueType.F64)}";
    }
}
