namespace NexusExamples;

public static class FanExample
{
    public static async Task Run(ExampleArgs args)
    {
        await using var session = await NexusSession.OpenAsync(args.Ip);
        var api = session.Api;

        var fan = await api.GetFanThreshold();
        Console.WriteLine($"Fan threshold {fan.Current}°C (default {fan.Default}, range {fan.Min}-{fan.Max})" +
                          (fan.Read ? "" : " - not read from the fan controller: the last value Nexus set, or the default"));

        if (args.Arg(0) is not { } text)
            return;

        if (!int.TryParse(text, out int limit))
            throw new UsageException($"'{text}' is not a temperature in °C.");

        if (limit < fan.Default - 10)
            Console.WriteLine($"WARNING: {limit}°C is well below the default {fan.Default}°C - the fan will run fast and loud " +
                              "most of the time. Set it back with: fan " + fan.Default);

        var now = await api.SetFanThreshold(limit);
        Console.WriteLine($"Fan threshold is now {now.Current}°C.");
    }
}
