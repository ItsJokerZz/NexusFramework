using System.Globalization;

namespace NexusExamples;

public sealed class UsageException(string message) : Exception(message);

public sealed class ExampleArgs
{
    private readonly List<string> _positional = [];
    private readonly Dictionary<string, string?> _options = new(StringComparer.OrdinalIgnoreCase);

    public ExampleArgs(string ip, string[] rest, CancellationToken token)
    {
        Ip = ip;
        Token = token;

        for (int i = 0; i < rest.Length; i++)
        {
            if (!rest[i].StartsWith("--", StringComparison.Ordinal))
            {
                _positional.Add(rest[i]);
                continue;
            }

            string name = rest[i][2..];
            bool hasValue = i + 1 < rest.Length && !rest[i + 1].StartsWith("--", StringComparison.Ordinal)
                            && name is not ("yes" or "sweep");

            _options[name] = hasValue ? rest[++i] : null;
        }
    }

    public string Ip { get; }

    public CancellationToken Token { get; }

    public bool Yes => Flag("yes");

    public string? Arg(int index) => index < _positional.Count ? _positional[index] : null;

    public string? Option(string name) => _options.TryGetValue(name, out var value) ? value : null;

    public bool Flag(string name) => _options.ContainsKey(name);

    public static ulong ParseAddress(string text)
    {
        string hex = text.StartsWith("0x", StringComparison.OrdinalIgnoreCase) ? text[2..] : text;

        return ulong.TryParse(hex, NumberStyles.HexNumber, CultureInfo.InvariantCulture, out ulong address)
            ? address
            : throw new UsageException($"'{text}' is not a hex address.");
    }
}
