using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using System.Text;
using NexusFramework;
using static NexusFramework.Definitions;
using NexusCompare = NexusFramework.Definitions.ScanCompare;
using NexusType = NexusFramework.Definitions.ScanValueType;

#if LIBFRAME4
namespace libframe4
{
    public partial class FRAME4
#else
namespace libdebug
{
    public partial class PS4DBG
#endif
    {
        private const int MaxScanResults = 1_000_000;
        private const int ScanPage = 10_000;

        private sealed class ScanRequest
        {
            public bool Nothing;
            public NexusCompare Compare;
            public string Value;
            public string Value2;
            public double? Epsilon;
        }

        private static NexusType TypeOf(object value)
        {
            switch (value)
            {
                case bool _:
                case byte _: return NexusType.U8;
                case sbyte _: return NexusType.I8;
                case ushort _: return NexusType.U16;
                case short _: return NexusType.I16;
                case uint _: return NexusType.U32;
                case int _: return NexusType.I32;
                case ulong _: return NexusType.U64;
                case long _: return NexusType.I64;
                case float _: return NexusType.F32;
                case double _: return NexusType.F64;
                case byte[] _:
#if !LIBFRAME4
                case string _:
#endif
                    return NexusType.Bytes;
                default:
                    throw new NotSupportedException("Requested scan value type is not supported! (Feed in Byte[] instead.)");
            }
        }

        private static bool IsFloat(object value) => value is float || value is double;

        private static string Text(object value)
        {
            switch (value)
            {
                case null: return null;
                case bool b: return b ? "1" : "0";
                case float f: return f.ToString("R", CultureInfo.InvariantCulture);
                case double d: return d.ToString("R", CultureInfo.InvariantCulture);
                case string s: return Pattern(Encoding.ASCII.GetBytes(s), null);
                case byte[] bytes: return Pattern(bytes, null);
                default: return ((IFormattable)value).ToString(null, CultureInfo.InvariantCulture);
            }
        }

        private static string Pattern(byte[] bytes, byte[] mask)
            => string.Join(" ", bytes.Select((b, i) => mask == null || mask[i] != 0 ? b.ToString("X2") : "??"));

        private static object Add(object a, object b, bool subtract)
        {
            unchecked
            {
                switch (a)
                {
                    case float f: return subtract ? f - (float)b : f + (float)b;
                    case double d: return subtract ? d - (double)b : d + (double)b;
                    case bool _: a = (byte)((bool)a ? 1 : 0); b = (byte)((bool)b ? 1 : 0); break;
                }

                long x = Bits(a), y = Bits(b), sum = subtract ? x - y : x + y;

                switch (a)
                {
                    case byte _: return (byte)sum;
                    case sbyte _: return (sbyte)sum;
                    case ushort _: return (ushort)sum;
                    case short _: return (short)sum;
                    case uint _: return (uint)sum;
                    case int _: return (int)sum;
                    case ulong _: return (ulong)sum;
                    default: return sum;
                }
            }
        }

        private static long Bits(object value)
            => value is ulong u ? unchecked((long)u) : Convert.ToInt64(value, CultureInfo.InvariantCulture);

        private static ScanRequest Between(object value, object extra)
        {
            if (IsFloat(value))
            {
                bool ordered = Convert.ToDouble(value) <= Convert.ToDouble(extra);
                return new ScanRequest
                {
                    Compare = NexusCompare.Between,
                    Value = Text(ordered ? value : extra),
                    Value2 = Text(ordered ? extra : value),
                };
            }

            decimal a = Convert.ToDecimal(value), b = Convert.ToDecimal(extra);
            decimal low = Math.Min(a, b) + 1, high = Math.Max(a, b) - 1;

            return new ScanRequest
            {
                Nothing = low > high,
                Compare = NexusCompare.Between,
                Value = low.ToString(CultureInfo.InvariantCulture),
                Value2 = high.ToString(CultureInfo.InvariantCulture),
            };
        }

        private static ScanRequest PlainRequest(ScanCompareType compare, object value, object extra)
        {
            bool exactOnly = value is byte[] || value is string;

            switch (compare)
            {
                case ScanCompareType.ExactValue:
                    return new ScanRequest { Compare = NexusCompare.Exact, Value = Text(value) };
                case ScanCompareType.FuzzyValue:
                    return new ScanRequest { Nothing = !IsFloat(value), Compare = NexusCompare.Exact, Value = Text(value), Epsilon = 1 };
                case ScanCompareType.BiggerThan:
                    return new ScanRequest { Nothing = exactOnly, Compare = NexusCompare.Bigger, Value = Text(value) };
                case ScanCompareType.SmallerThan:
                    return new ScanRequest { Nothing = exactOnly, Compare = NexusCompare.Smaller, Value = Text(value) };
                case ScanCompareType.ValueBetween:
                    if (exactOnly)
                        return new ScanRequest { Nothing = true };
                    if (extra == null)
                        throw new ArgumentNullException("extraValue", "ValueBetween needs both ends.");
                    return Between(value, extra);
                default:
                    return null;
            }
        }

        private static ScanRequest FirstRequest(ScanCompareType compare, object value, object previous)
        {
            ScanRequest plain = PlainRequest(compare, value, previous);
            if (plain != null)
                return plain;

            if (compare == ScanCompareType.UnknownInitialValue)
                return new ScanRequest { Compare = NexusCompare.Unknown };

            if (value is byte[] || value is string)
                return new ScanRequest { Nothing = true };

            if (previous == null)
                throw new ArgumentNullException("extraValue", $"{compare} needs the earlier value.");

            switch (compare)
            {
                case ScanCompareType.IncreasedValue:
                    return new ScanRequest { Compare = NexusCompare.Bigger, Value = Text(previous) };
                case ScanCompareType.DecreasedValue:
                    return new ScanRequest { Compare = NexusCompare.Smaller, Value = Text(previous) };
                case ScanCompareType.IncreasedValueBy:
                    return new ScanRequest { Compare = NexusCompare.Exact, Value = Text(Add(previous, value, subtract: false)) };
                case ScanCompareType.DecreasedValueBy:
                    return new ScanRequest { Compare = NexusCompare.Exact, Value = Text(Add(previous, value, subtract: true)) };
                case ScanCompareType.ChangedValue:
                    return new ScanRequest { Compare = NexusCompare.NotEqual, Value = Text(previous) };
                case ScanCompareType.UnchangedValue:
                    return new ScanRequest { Compare = NexusCompare.Exact, Value = Text(previous) };
                default:
                    throw new ArgumentOutOfRangeException(nameof(compare), compare, null);
            }
        }

        private ScanStatus StartScan(int pid, object value, ScanRequest request, ScanRange range)
            => Send(() => api.FirstScan(TypeOf(value), request.Compare, request.Value, request.Value2, range,
                                        Target(pid), request.Epsilon, false, MaxScanResults));

        private List<ulong> ReadScanResults(long count)
        {
            var addresses = new List<ulong>((int)count);

            while (addresses.Count < count)
            {
                var page = Send(() => api.GetScanResults(addresses.Count, ScanPage));
                if (page.Count == 0)
                    break;

                addresses.AddRange(page.Select(r => r.Address));
            }

            return addresses;
        }
    }
}
