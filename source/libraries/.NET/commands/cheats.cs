using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using System.Text.Json;
using System.Threading.Tasks;
using System.Xml.Linq;
using static NexusFramework.Definitions;

namespace NexusFramework
{
    public class CheatFile
    {
        public string Name { get; internal set; } = string.Empty;
        public string TitleId { get; internal set; } = string.Empty;

        public string Version { get; internal set; } = string.Empty;
        public string Process { get; internal set; } = string.Empty;
        public List<string> Credits { get; internal set; } = new();
        public List<CheatMod> Mods { get; internal set; } = new();
    }

    public class CheatMod
    {
        public string Name { get; internal set; } = string.Empty;

        public bool IsButton { get; internal set; }
        public List<CheatLine> Lines { get; internal set; } = new();

        public override string ToString() => Name;
    }

    public class CheatLine
    {
        public ulong Offset { get; internal set; }
        public int? Section { get; internal set; }
        public byte[] On { get; internal set; } = Array.Empty<byte>();
        public byte[] Off { get; internal set; } = Array.Empty<byte>();
    }

    public enum CheatState
    {
        Off,

        On,

        Mismatch
    }

    public partial class Library
    {
        public static CheatFile ParseCheatFile(string fileName, string text)
        {
            if (fileName.EndsWith(".mc4", StringComparison.OrdinalIgnoreCase))
                throw new NotSupportedException(".mc4 cheats are encrypted; use the .json or .shn version");

            return fileName.EndsWith(".shn", StringComparison.OrdinalIgnoreCase) ? ParseShn(text) : ParseJsonCheats(text);
        }

        private static byte[] CheatBytes(string? text)
        {
            string hex = new string((text ?? string.Empty).Where(Uri.IsHexDigit).ToArray());
            if (hex.Length % 2 != 0)
                throw new FormatException($"Odd number of hex digits in \"{text}\"");

            return Enumerable.Range(0, hex.Length / 2)
                .Select(i => byte.Parse(hex.Substring(i * 2, 2), NumberStyles.HexNumber, CultureInfo.InvariantCulture))
                .ToArray();
        }

        private static ulong CheatOffset(string? text)
        {
            string t = (text ?? "0").Trim();
            if (t.StartsWith("0x", StringComparison.OrdinalIgnoreCase))
                t = t.Substring(2);
            return ulong.Parse(t, NumberStyles.HexNumber, CultureInfo.InvariantCulture);
        }

        private static CheatFile ParseJsonCheats(string text)
        {
            using var doc = JsonDocument.Parse(text);
            var root = doc.RootElement;
            string Str(JsonElement e, string key) => e.TryGetProperty(key, out var v) && v.ValueKind == JsonValueKind.String ? v.GetString() ?? "" : "";

            var file = new CheatFile
            {
                Name = Str(root, "name"),
                TitleId = Str(root, "id"),
                Version = Str(root, "version"),
                Process = Str(root, "process"),
            };

            if (root.TryGetProperty("credits", out var credits) && credits.ValueKind == JsonValueKind.Array)
                file.Credits = credits.EnumerateArray().Select(c => c.ToString()).ToList();

            if (root.TryGetProperty("mods", out var mods) && mods.ValueKind == JsonValueKind.Array)
                foreach (var m in mods.EnumerateArray())
                {
                    var mod = new CheatMod { Name = Str(m, "name"), IsButton = Str(m, "type") == "button" };

                    if (m.TryGetProperty("memory", out var memory) && memory.ValueKind == JsonValueKind.Array)
                        foreach (var l in memory.EnumerateArray())
                            mod.Lines.Add(new CheatLine { Offset = CheatOffset(Str(l, "offset")), On = CheatBytes(Str(l, "on")), Off = CheatBytes(Str(l, "off")) });

                    file.Mods.Add(mod);
                }

            return file;
        }

        internal static string CleanShn(string text)
        {
            int end = text.LastIndexOf("</Trainer>", StringComparison.OrdinalIgnoreCase);
            if (end >= 0)
                text = text.Substring(0, end + "</Trainer>".Length);
            return new string(text.Where(c => c == '\t' || c == '\n' || c == '\r' || c >= ' ').ToArray());
        }

        private static CheatFile ParseShn(string text)
        {
            var trainer = XDocument.Parse(CleanShn(text)).Root ?? throw new FormatException("Not a .shn trainer");
            string Attr(XElement e, string name) => (string?)e.Attribute(name) ?? "";

            return new CheatFile
            {
                Name = Attr(trainer, "Game"),
                TitleId = Attr(trainer, "Cusa"),
                Version = Attr(trainer, "Version"),
                Process = Attr(trainer, "Process"),
                Credits = string.IsNullOrEmpty(Attr(trainer, "Moder")) ? new List<string>() : new List<string> { Attr(trainer, "Moder") },
                Mods = trainer.Elements("Cheat").Select(c => new CheatMod
                {
                    Name = Attr(c, "Text"),
                    Lines = c.Elements("Cheatline").Select(l => new CheatLine
                    {
                        Offset = CheatOffset((string?)l.Element("Offset")),
                        Section = int.TryParse((string?)l.Element("Section"), out int s) ? s : 0,
                        On = CheatBytes((string?)l.Element("ValueOn")),
                        Off = CheatBytes((string?)l.Element("ValueOff")),
                    }).ToList()
                }).ToList()
            };
        }

        private async Task<(ulong Base, List<ulong> Sections)> CheatLayout(ProcessTarget? process)
        {
            var modules = await CallAsync("get_all_modules", Utilities.Query(Utilities.Proc(process))).ConfigureAwait(false);

            var list = Json.List(modules, "LIST", m => m);
            if (list.Count == 0)
                throw new InvalidOperationException("The process has no main executable to patch.");

            var main = list.FirstOrDefault(m => Json.Int(m, "HANDLE") == 0);
            ulong baseAddress = Json.Hex(main.ValueKind == JsonValueKind.Undefined ? list[0] : main, "BASE");

            var maps = await CallAsync("get_vm_maps", Utilities.Query(Utilities.Proc(process), ("list", true))).ConfigureAwait(false);

            var entries = Json.List(maps, "MAPS", m => (Start: Json.Hex(m, "START"), End: Json.Hex(m, "END"),
                                                         Name: Json.Str(m, "NAME"), Prot: Json.Int(m, "PROT")));

            var home = entries.FirstOrDefault(e => baseAddress >= e.Start && baseAddress < e.End);
            var sections = home.Name == null
                ? new List<ulong>()
                : entries.Where(e => e.Name == home.Name && e.Prot != 0 && e.Start >= baseAddress)
                         .OrderBy(e => e.Start).Select(e => e.Start).ToList();

            return (baseAddress, sections.Count > 0 ? sections : new List<ulong> { baseAddress });
        }

        private static ulong CheatAddress(CheatLine line, (ulong Base, List<ulong> Sections) layout)
        {
            ulong from = line.Section is int s && s >= 0 && s < layout.Sections.Count ? layout.Sections[s] : layout.Base;
            return from + line.Offset;
        }

        public async Task<CheatState> GetCheatState(CheatMod mod, ProcessTarget? process = null)
        {
            var layout = await CheatLayout(process).ConfigureAwait(false);
            bool allOn = true, allOff = true;

            foreach (var line in mod.Lines)
            {
                int length = Math.Max(line.On.Length, line.Off.Length);
                if (length == 0)
                    continue;

                byte[] now = await ReadMemoryPartial(CheatAddress(line, layout), (uint)length, process).ConfigureAwait(false);
                allOn &= line.On.Length > 0 && now.Take(line.On.Length).SequenceEqual(line.On);
                allOff &= line.Off.Length > 0 && now.Take(line.Off.Length).SequenceEqual(line.Off);
            }

            return allOn ? CheatState.On : allOff ? CheatState.Off : CheatState.Mismatch;
        }

        public async Task SetCheat(CheatMod mod, bool enable, ProcessTarget? process = null)
        {
            var layout = await CheatLayout(process).ConfigureAwait(false);

            foreach (var line in mod.Lines)
            {
                byte[] data = enable ? line.On : line.Off;
                if (data.Length > 0)
                    await WriteMemory(CheatAddress(line, layout), data, process).ConfigureAwait(false);
            }
        }
    }
}
