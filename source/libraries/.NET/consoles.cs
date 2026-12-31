using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text.Json;

namespace NexusFramework
{
    public sealed class SavedConsole
    {
        public string Id { get; set; } = string.Empty;
        public string Name { get; set; } = string.Empty;
        public string Type { get; set; } = string.Empty;
        public string IP { get; set; } = string.Empty;

        public override string ToString() => $"{Type} {Name} @ {IP}".Trim();
    }

    public sealed class ConsoleBook
    {
        private static readonly JsonSerializerOptions Format = new JsonSerializerOptions { WriteIndented = true };

        private readonly object sync = new object();
        private readonly string path;
        private readonly List<SavedConsole> consoles;

        public static string DefaultPath { get; } = Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "NexusFramework", "consoles.json");

        public ConsoleBook(string? path = null)
        {
            this.path = path ?? DefaultPath;
            consoles = File.Exists(this.path)
                ? JsonSerializer.Deserialize<List<SavedConsole>>(File.ReadAllText(this.path)) ?? new List<SavedConsole>()
                : new List<SavedConsole>();
        }

        public IReadOnlyList<SavedConsole> Consoles
        {
            get { lock (sync) return consoles.ToList(); }
        }

        public SavedConsole? Find(string nameOrAddress)
        {
            lock (sync)
                return consoles.FirstOrDefault(c => Same(c.IP, nameOrAddress) || Same(c.Name, nameOrAddress) || Same(c.Id, nameOrAddress));
        }

        public SavedConsole Save(Definitions.DiscoveredConsole console)
        {
            if (console == null)
                throw new ArgumentNullException(nameof(console));

            return Save(new SavedConsole { Id = console.Id, Name = console.Name, Type = console.Type, IP = console.IP });
        }

        public SavedConsole Save(SavedConsole console)
        {
            if (string.IsNullOrWhiteSpace(console?.IP))
                throw new ArgumentException("A saved console needs an address.", nameof(console));

            lock (sync)
            {
                consoles.RemoveAll(c => ReferenceEquals(c, console) || Same(c.IP, console!.IP) || Same(c.Id, console.Id));
                consoles.Add(console!);
                Write();
            }

            return console!;
        }

        public bool Remove(string nameOrAddress)
        {
            lock (sync)
            {
                var found = Find(nameOrAddress);
                if (found == null)
                    return false;

                consoles.Remove(found);
                Write();
                return true;
            }
        }

        private static bool Same(string a, string b)
            => !string.IsNullOrEmpty(a) && string.Equals(a, b, StringComparison.OrdinalIgnoreCase);

        private void Write()
        {
            Directory.CreateDirectory(Path.GetDirectoryName(Path.GetFullPath(path))!);

            string temporary = path + ".tmp";
            File.WriteAllText(temporary, JsonSerializer.Serialize(consoles, Format));

            if (File.Exists(path))
                File.Replace(temporary, path, null);
            else
                File.Move(temporary, path);
        }
    }
}
