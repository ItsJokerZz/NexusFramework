using System.Text;

namespace NexusExamples;

public static class FilesExample
{
    private const string Folder = "/data/nexus-examples";

    public static async Task Run(ExampleArgs args)
    {
        await using var session = await NexusSession.OpenAsync(args.Ip);
        var api = session.Api;

        foreach (var entry in (await api.ListDirectory("/data")).Take(15))
            Console.WriteLine($"  {(entry.IsDirectory ? "<dir>" : entry.Size.ToString("N0")),12}  {entry.Modified:yyyy-MM-dd HH:mm}  {entry}");

        string local = Path.Combine(Path.GetTempPath(), "nexus-hello.txt");
        await File.WriteAllTextAsync(local, $"Hello from {Environment.MachineName} at {DateTime.Now:O}\n", args.Token);

        try
        {
            await api.UploadFile(local, $"{Folder}/hello.txt");
            Console.WriteLine($"Uploaded {Folder}/hello.txt");

            await api.RenamePath($"{Folder}/hello.txt", $"{Folder}/renamed.txt");

            byte[] bytes = await api.ReadFile($"{Folder}/renamed.txt");
            Console.WriteLine($"Read back: {Encoding.UTF8.GetString(bytes).TrimEnd()}");

            byte[] first5 = await api.ReadFile($"{Folder}/renamed.txt", offset: 0, length: 5);
            Console.WriteLine($"First 5 bytes: {Encoding.UTF8.GetString(first5)}");

            string copy = await api.DownloadFile($"{Folder}/renamed.txt", Path.Combine(Path.GetTempPath(), "nexus-renamed.txt"));
            Console.WriteLine($"Downloaded to {copy}");

            foreach (var entry in await api.ListDirectory(Folder))
                Console.WriteLine($"  {entry.Path} {entry.Size} bytes, mode {Convert.ToString(entry.Mode, 8)}");
        }
        finally
        {
            File.Delete(local);

            ulong deleted = await api.DeletePath(Folder);
            Console.WriteLine($"Deleted {Folder} ({deleted} files).");
        }
    }
}
