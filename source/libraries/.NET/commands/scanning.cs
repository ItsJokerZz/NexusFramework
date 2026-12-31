using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using System.Threading.Tasks;
using static NexusFramework.Definitions;

namespace NexusFramework
{
    public partial class Library
    {
        private static readonly TimeSpan ScanTimeout = TimeSpan.FromMinutes(10);

        public async Task<AobScanResult> AobScan(string pattern, ScanRange? range = null, int maxResults = 100, ProcessTarget? process = null)
        {
            var pairs = new List<(string, object?)> { Utilities.Proc(process), ("pattern", pattern), ("max", maxResults) };
            pairs.AddRange(RangeQuery(range));

            var json = await CallAsync("aob_scan", Utilities.Query(pairs.ToArray()), ScanTimeout).ConfigureAwait(false);

            return new AobScanResult
            {
                Addresses = Json.ULongArray(json, "RESULTS"),
                Regions = Json.Int(json, "REGIONS"),
                BytesScanned = Json.ULong(json, "SCANNED"),
                BytesUnreadable = Json.ULong(json, "UNREADABLE"),
                Truncated = Json.Bool(json, "TRUNCATED"),
                TimeMs = Json.Long(json, "TIME_MS"),
            };
        }

        public async Task<ulong[][]> AobScanMany(IEnumerable<string> patterns, ScanRange? range = null, int maxResults = 1,
                                                 ProcessTarget? process = null)
        {
            var body = new Dictionary<string, object> { ["patterns"] = patterns.ToArray(), ["max"] = maxResults };

            foreach ((string key, object? value) in RangeQuery(range).Append(Utilities.Proc(process)))
                if (value != null)
                    body[key] = value;

            var json = await PostAsync("aob_scan", body, ScanTimeout).ConfigureAwait(false);
            return Json.List(json, "RESULTS", list => list.EnumerateArray().Select(Json.ParseUnsigned).ToArray()).ToArray();
        }

        public async Task<ulong> AobScanFirst(string pattern, string? module = null, ProcessTarget? process = null)
        {
            var result = await AobScan(pattern, new ScanRange { Module = module }, 1, process).ConfigureAwait(false);
            return result.Addresses.Length > 0 ? result.Addresses[0] : 0;
        }

        public async Task<ulong> ArrayOfBytesScan(string[] pattern, ulong start, ulong end, ProcessTarget? process = null)
        {
            var result = await AobScan(string.Join(" ", pattern),
                new ScanRange { Start = start, End = end }, 1, process).ConfigureAwait(false);

            return result.Addresses.Length > 0 ? result.Addresses[0] : 0;
        }

        public async Task<List<CrossReference>> FindReferences(ulong address, string? module = null, bool includePointers = true,
            ulong size = 1, int max = 500, ProcessTarget? process = null)
        {
            var json = await CallAsync("find_xrefs",
                Utilities.Query(Utilities.Proc(process), ("address", Utilities.Hex(address)), ("module", module),
                    ("data", includePointers), ("size", size), ("max", max)),
                TimeSpan.FromMinutes(3)).ConfigureAwait(false);

            return Json.List(json, "RESULTS", r => new CrossReference
            {
                Address = Json.Hex(r, "ADDRESS"),
                Kind = Json.Str(r, "KIND"),
                Bytes = Utilities.FromHex(Json.Str(r, "BYTES")),
            });
        }

        public async Task<ScanStatus> FirstScan(ScanValueType type, ScanCompare compare, string? value, string? value2 = null,
                                                ScanRange? range = null, ProcessTarget? process = null, double? epsilon = null,
                                                bool utf16 = false, int maxResults = 1_000_000, bool plainNumbersOnly = false)
        {
            var pairs = new List<(string, object?)>
            {
                Utilities.Proc(process), ("type", TypeName(type)), ("compare", CompareName(compare)),
                ("value", value), ("value2", value2), ("epsilon", epsilon),
                ("utf16", utf16 ? (object)true : null), ("max", maxResults),
                ("simple", plainNumbersOnly ? (object)true : null)
            };
            pairs.AddRange(RangeQuery(range));

            return ParseScanStatus(await CallAsync("scan_start", Utilities.Query(pairs.ToArray()), ScanTimeout).ConfigureAwait(false));
        }

        public Task<ScanStatus> FirstScan<T>(T value, ScanCompare compare = ScanCompare.Exact, T? value2 = null,
                                             ScanRange? range = null, ProcessTarget? process = null, double? epsilon = null)
            where T : unmanaged
            => FirstScan(ScanTypeOf<T>(), compare, Invariant(value), Invariant(value2), range, process, epsilon);

        public async Task<ScanStatus> NextScan(ScanCompare compare, string? value = null, string? value2 = null, double? epsilon = null,
                                               bool plainNumbersOnly = false)
        {
            var json = await CallAsync("scan_next",
                Utilities.Query(("compare", CompareName(compare)), ("value", value), ("value2", value2), ("epsilon", epsilon),
                    ("simple", plainNumbersOnly ? (object)true : null)),
                ScanTimeout).ConfigureAwait(false);

            return ParseScanStatus(json);
        }

        public Task<ScanStatus> NextScan<T>(ScanCompare compare, T value, T? value2 = null, double? epsilon = null)
            where T : unmanaged
            => NextScan(compare, Invariant(value), Invariant(value2), epsilon);

        public async Task<List<ScanResult>> GetScanResults(int offset = 0, int count = 100, bool live = false)
        {
            var json = await CallAsync("scan_results",
                Utilities.Query(("offset", offset), ("count", count), ("live", live ? (object)true : null))).ConfigureAwait(false);

            return Json.List(json, "RESULTS", item => new ScanResult
            {
                Address = Json.ULong(item, "ADDRESS"),
                Value = Json.Str(item, "VALUE"),
                PreviousValue = Json.OptionalStr(item, "PREVIOUS"),
            });
        }

        public async Task<ScanStatus> GetScanStatus()
            => ParseScanStatus(await CallAsync("scan_status").ConfigureAwait(false));

        public async Task<bool> CancelScan()
            => Json.Bool(await CallAsync("scan_cancel").ConfigureAwait(false), "CANCELLED");

        public async Task ClearScan()
        {
            await CallAsync("scan_clear").ConfigureAwait(false);
        }

        private static (string, object?)[] RangeQuery(ScanRange? range) => new (string, object?)[]
        {
            ("start", range?.Start is ulong s ? Utilities.Hex(s) : null),
            ("end", range?.End is ulong e ? Utilities.Hex(e) : null),
            ("module", range?.Module),
            ("prot", range?.Protection is MemoryProtection p ? (uint?)p : null),
            ("align", range?.Alignment),
        };

        private static ScanStatus ParseScanStatus(System.Text.Json.JsonElement json) => new ScanStatus
        {
            Active = Json.Bool(json, "ACTIVE"),
            Busy = Json.Bool(json, "BUSY"),
            PID = Json.Int(json, "PID"),
            Type = Json.Str(json, "TYPE"),
            Count = Json.Long(json, "COUNT"),
            Passes = Json.Int(json, "PASSES"),
            Truncated = Json.Bool(json, "TRUNCATED"),
            Cancelled = Json.Bool(json, "CANCELLED"),
            TimeMs = Json.Long(json, "TIME_MS"),
            BytesScanned = Json.ULong(json, "SCANNED"),
            BytesUnreadable = Json.ULong(json, "UNREADABLE"),
        };

        private static string TypeName(ScanValueType type) => type.ToString().ToLowerInvariant();

        private static string CompareName(ScanCompare compare) => compare switch
        {
            ScanCompare.Exact => "exact",
            ScanCompare.NotEqual => "not",
            ScanCompare.Bigger => "bigger",
            ScanCompare.Smaller => "smaller",
            ScanCompare.Between => "between",
            ScanCompare.Increased => "increased",
            ScanCompare.Decreased => "decreased",
            ScanCompare.Changed => "changed",
            ScanCompare.Unchanged => "unchanged",
            ScanCompare.IncreasedBy => "increased_by",
            ScanCompare.DecreasedBy => "decreased_by",
            ScanCompare.Unknown => "unknown",
            _ => throw new ArgumentOutOfRangeException(nameof(compare))
        };

        private static ScanValueType ScanTypeOf<T>() => typeof(T) switch
        {
            Type t when t == typeof(byte) => ScanValueType.U8,
            Type t when t == typeof(ushort) => ScanValueType.U16,
            Type t when t == typeof(uint) => ScanValueType.U32,
            Type t when t == typeof(ulong) => ScanValueType.U64,
            Type t when t == typeof(sbyte) => ScanValueType.I8,
            Type t when t == typeof(short) => ScanValueType.I16,
            Type t when t == typeof(int) => ScanValueType.I32,
            Type t when t == typeof(long) => ScanValueType.I64,
            Type t when t == typeof(float) => ScanValueType.F32,
            Type t when t == typeof(double) => ScanValueType.F64,
            _ => throw new NotSupportedException($"Cannot scan for {typeof(T)}.")
        };

        private static string? Invariant(object? value) => value switch
        {
            null => null,
            float f => f.ToString("R", CultureInfo.InvariantCulture),
            double d => d.ToString("R", CultureInfo.InvariantCulture),
            IFormattable f => f.ToString(null, CultureInfo.InvariantCulture),
            _ => value.ToString()
        };
    }
}
