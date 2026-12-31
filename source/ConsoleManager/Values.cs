using System.Globalization;
using System.Text;
using NexusFramework;
using static NexusFramework.Definitions;

namespace ConsoleManager;

public static class Values
{
    public static readonly (string Text, ScanValueType Type, int Size)[] Types =
    [
        ("Byte", ScanValueType.U8, 1), ("2 bytes", ScanValueType.I16, 2), ("4 bytes", ScanValueType.I32, 4), ("8 bytes", ScanValueType.I64, 8),
        ("Unsigned 2", ScanValueType.U16, 2), ("Unsigned 4", ScanValueType.U32, 4), ("Unsigned 8", ScanValueType.U64, 8),
        ("Float", ScanValueType.F32, 4), ("Double", ScanValueType.F64, 8), ("Text", ScanValueType.String, 32), ("Hex bytes", ScanValueType.Bytes, 16),
    ];

    public static List<string> Names => Types.Select(t => t.Text).ToList();

    public static byte[] Parse(ScanValueType type, string text)
    {
        var culture = CultureInfo.InvariantCulture;
        text = text.Trim();
        try
        {
            bool hex = text.StartsWith("0x", StringComparison.OrdinalIgnoreCase);
            Int128 whole = type is ScanValueType.F32 or ScanValueType.F64 or ScanValueType.String or ScanValueType.Bytes ? 0
                : hex ? ulong.Parse(text[2..], NumberStyles.HexNumber, culture) : Int128.Parse(text, culture);
            return type switch
            {
                ScanValueType.U8 or ScanValueType.I8 => [Fit(whole, 8)[0]],
                ScanValueType.I16 or ScanValueType.U16 => Fit(whole, 16),
                ScanValueType.I32 or ScanValueType.U32 => Fit(whole, 32),
                ScanValueType.I64 or ScanValueType.U64 => Fit(whole, 64),
                ScanValueType.F32 => BitConverter.GetBytes(float.Parse(text, culture)),
                ScanValueType.F64 => BitConverter.GetBytes(double.Parse(text, culture)),
                ScanValueType.String => Encoding.UTF8.GetBytes(text + "\0"),
                _ => Convert.FromHexString(text.Replace(" ", "")),
            };
        }
        catch (Exception ex) when (ex is FormatException or OverflowException or ArgumentException)
        {
            throw new InvalidOperationException($"\"{text}\" does not fit the chosen type.");
        }
    }

    private static byte[] Fit(Int128 value, int bits)
    {
        if (value < -((Int128)1 << bits - 1) || value >= (Int128)1 << bits) throw new OverflowException();
        return BitConverter.GetBytes(unchecked((ulong)value))[..(bits / 8)];
    }

    public static string Show(ScanValueType type, ReadOnlySpan<byte> data)
    {
        var culture = CultureInfo.InvariantCulture;
        int size = Types.First(t => t.Type == type).Size;
        if (data.Length < size && type is not (ScanValueType.String or ScanValueType.Bytes)) return "–";
        return type switch
        {
            ScanValueType.U8 => data[0].ToString(),
            ScanValueType.I16 => BitConverter.ToInt16(data).ToString(),
            ScanValueType.U16 => BitConverter.ToUInt16(data).ToString(),
            ScanValueType.I32 => BitConverter.ToInt32(data).ToString(),
            ScanValueType.U32 => BitConverter.ToUInt32(data).ToString(),
            ScanValueType.I64 => BitConverter.ToInt64(data).ToString(),
            ScanValueType.U64 => BitConverter.ToUInt64(data).ToString(),
            ScanValueType.F32 => BitConverter.ToSingle(data).ToString("G7", culture),
            ScanValueType.F64 => BitConverter.ToDouble(data).ToString("G15", culture),
            ScanValueType.String => Encoding.UTF8.GetString(data.IndexOf((byte)0) is var end and >= 0 ? data[..end] : data),
            _ => Ui.Hex(data.ToArray()),
        };
    }
}
