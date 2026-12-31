using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Threading;
using Microsoft.Win32;
using NexusFramework;

namespace ConsoleManager.Pages;

public sealed record FileRow(Definitions.FileEntry Entry)
{
    public string Glyph => Entry.IsDirectory ? "\uE8B7" : "\uE8A5";
    public string Size => Entry.IsDirectory ? "" : Shell.Size(Entry.Size);
    public string Modified => Entry.Modified.Year > 1970 ? Entry.Modified.ToString("g") : "";
    public string Mode => Convert.ToString(Entry.Mode & 0xFFF, 8).PadLeft(4, '0');
}

public sealed record JobRow(int Id, string Name, string Text, double Percent);

public partial class FilesPage : UserControl, IPage
{
    private static readonly string[] PlaceList =
        ["Go to", "/data", "/data/nexHEN/payloads", "/user/app", "/user/data", "/mnt/usb0", "/mnt/ext0", "/system_data", "/"];

    private readonly DispatcherTimer timer = new() { Interval = TimeSpan.FromSeconds(1) };
    private readonly HashSet<int> followed = [];
    private string folder = "";

    private static Session Session => Session.Current;
    private FileRow[] Picked => Entries.SelectedItems.Cast<FileRow>().ToArray();

    public FilesPage()
    {
        InitializeComponent();
        Places.ItemsSource = PlaceList;
        Places.SelectedIndex = 0;
        timer.Tick += async (_, _) => await FollowJobs();
    }

    public Task Show()
    {
        timer.Start();
        return folder.Length > 0 ? Task.CompletedTask : Open("/data");
    }

    public void Hide() => timer.Stop();

    private async Task Open(string path)
    {
        var entries = await Session.Api.ListDirectory(path);
        folder = path;
        PathBox.Text = path;

        var rows = entries.OrderByDescending(e => e.IsDirectory).ThenBy(e => e.Name, StringComparer.CurrentCultureIgnoreCase)
            .Select(e => new FileRow(e)).ToList();
        Entries.ItemsSource = rows;
        if (rows.Count > 0) Entries.ScrollIntoView(rows[0]);

        int folders = entries.Count(e => e.IsDirectory);
        ulong size = entries.Where(e => !e.IsDirectory).Aggregate(0UL, (sum, e) => sum + e.Size);
        Summary.Text = $"{Shell.Count(folders, "folder")}, {Shell.Count(entries.Count - folders, "file")}, {Shell.Size(size)}";
    }

    public Task Browse(string path) => Open(path);

    private void OnView(object sender, RoutedEventArgs e)
    {
        if (Picked is [var row]) Open(row);
    }

    private void OnNewFile(object sender, RoutedEventArgs e) => Go(async () =>
    {
        var values = await Shell.Prompt("New file", "In " + folder, "Create", new Field("Name", Hint: "notes.txt"));
        if (values == null || values[0].Trim().Length == 0) return;
        string name = values[0].Trim();
        if (name.Contains('/')) throw new InvalidOperationException("A name has no slash in it.");
        if (Entries.Items.Cast<FileRow>().Any(r => r.Entry.Name == name)) throw new InvalidOperationException(name + " is already there.");
        await FileViewer.Write(Child(name), [(byte)'\n']);
        await Reload();
    }, "Could not make the file");

    private void OnSearch(object sender, RoutedEventArgs e) => Go(async () =>
    {
        var values = await Shell.Prompt("Search " + folder, "Looks through this folder and everything below it.", "Search", new Field("Name", Hint: "*.pkg"));
        if (values == null || values[0].Trim().Length == 0) return;

        Summary.Text = "Searching";
        var (files, complete) = await Session.Api.FindFiles(values[0].Trim(), folder, 500);
        Summary.Text = "";
        var table = new Table<Definitions.FileEntry>(("Path", 0, f => f.Path), ("Size", 90, f => f.IsDirectory ? "Folder" : Shell.Size(f.Size)));
        table.Opened += f => Shown(f);
        table.Menu("Show in its folder", f => { Shown(f); return Task.CompletedTask; }, "");
        table.Menu("Copy path", f => { Shell.Copy(f.Path, "Path"); return Task.CompletedTask; }, "");
        table.Fill(files);
        Shell.Sheet($"{files.Count:N0} found{(complete ? "" : ", there may be more")}", table, 760, 520);

        void Shown(Definitions.FileEntry file)
        {
            Shell.CloseSheet();
            Go(async () =>
            {
                await Open(file.IsDirectory ? file.Path : file.Path[..Math.Max(1, file.Path.LastIndexOf('/'))]);
                if (Entries.Items.Cast<FileRow>().FirstOrDefault(r => r.Entry.Path == file.Path) is not { } row) return;
                Entries.SelectedItem = row;
                Entries.ScrollIntoView(row);
            }, "Could not open the folder");
        }
    }, "Could not search");

    private void OnPermissions(object sender, RoutedEventArgs e) => Go(async () =>
    {
        var rows = Picked;
        if (rows.Length == 0) return;
        const string only = "Only what is picked", all = "Everything inside too";
        var fields = new List<Field> { new("Mode, in octal", rows[0].Mode) };
        if (rows.Any(r => r.Entry.IsDirectory)) fields.Add(new Field("Apply to", only, Choices: [only, all]));
        var values = await Shell.Prompt("Permissions", "0777 lets every process read, write and run it.", "Change", [.. fields]);
        if (values == null) return;
        foreach (var row in rows) await Session.Api.SetPermissions(row.Entry.Path, values[0].Trim(), values.Length > 1 && values[1] == all);
        await Reload();
    }, "Could not change the permissions");

    private void OnProperties(object sender, RoutedEventArgs e) => Go(async () =>
    {
        if (Picked is not [var row]) return;
        var entry = row.Entry;
        string text = $"{entry.Path}\nChanged {row.Modified}\nMode {row.Mode}{(entry.IsLink ? "\nA link" : "")}";
        if (entry.IsDirectory)
        {
            var size = await Session.Api.GetPathSize(entry.Path);
            text += $"\n{Shell.Size(size.Size)} in {Shell.Count((int)size.Files, "file")} and {Shell.Count((int)size.Folders, "folder")}{(size.Complete ? "" : ", or more")}";
        }
        else text += $"\n{Shell.Size(entry.Size)} ({entry.Size:N0} bytes)";
        if (await Shell.Ask(entry.Name, text, "Copy path")) Shell.Copy(entry.Path, "Path");
    }, "Could not read its properties");

    private void OnLoadPlugin(object sender, RoutedEventArgs e) => Go(async () =>
    {
        if (Picked is not [var row]) return;
        if (!Session.GameRunning) throw new InvalidOperationException("Start a game first.");
        var module = await Session.Api.LoadModule(row.Entry.Path, Definitions.ProcessTarget.Pid(Session.AppPid));
        Shell.Toast(module?.AlreadyLoaded == true ? "Already loaded" : "Plugin loaded", $"{row.Entry.Name} in {Session.AppName}");
    }, "Could not load the plugin");

    private Task Reload() => Open(folder);
    private string Child(string name) => folder == "/" ? "/" + name : folder + "/" + name;
    private static async void Go(Func<Task> work, string failed) => await Shell.Try(work, failed);

    private async Task FollowJobs()
    {
        if (!Session.Connected || !IsVisible) return;
        timer.Stop();

        try
        {
            var jobs = await Session.Api.GetCopies();
            Jobs.ItemsSource = jobs.Where(j => j.Running).Select(j => new JobRow(j.Id, $"{Verb(j.Kind)} {Path.GetFileName(j.From)}",
                j.Total > 0 ? $"{Shell.Size(j.Done)} of {Shell.Size(j.Total)}" : Shell.Size(j.Done),
                j.Total > 0 ? j.Done * 100.0 / j.Total : 0)).ToList();

            bool changed = false;
            foreach (var job in jobs)
            {
                if (job.Running)
                {
                    followed.Add(job.Id);
                    continue;
                }
                if (!followed.Remove(job.Id)) continue;

                string name = Path.GetFileName(job.From);
                if (job.State == "error") Shell.Toast(Verb(job.Kind) + " failed", job.Error ?? name, Tone.Danger);
                else if (job.State == "done" && job.Kind != "checksum") Shell.Toast("Finished", $"{Verb(job.Kind)} {name}");
                changed |= job.Kind != "checksum";
            }
            if (changed) await Reload();
        }
        catch (Exception ex) when (ex is NexusFrameworkException or System.Net.Http.HttpRequestException or OperationCanceledException)
        {
            Jobs.ItemsSource = null;
        }
        finally
        {
            if (IsVisible) timer.Start();
        }
    }

    private static string Verb(string kind) => kind switch
    {
        "extract" => "Extracting",
        "download" => "Downloading",
        "checksum" => "Checking",
        _ => "Copying",
    };

    private void OnUp(object sender, RoutedEventArgs e)
    {
        if (folder.Length > 1) Go(() => Open(folder[..Math.Max(1, folder.LastIndexOf('/'))]), "Could not open the folder");
    }

    private void OnReload(object sender, RoutedEventArgs e) => Shell.Run(sender, Reload, "Could not open the folder");

    private void OnPlace(object sender, SelectionChangedEventArgs e)
    {
        if (Places.SelectedIndex <= 0) return;
        string place = (string)Places.SelectedItem;
        Places.SelectedIndex = 0;
        Go(() => Open(place), "Could not open " + place);
    }

    private void OnPathKey(object sender, KeyEventArgs e)
    {
        if (e.Key != Key.Enter) return;
        string path = "/" + PathBox.Text.Trim().Trim('/');
        Go(() => Open(path), "Could not open " + path);
    }

    private void OnOpen(object sender, MouseButtonEventArgs e)
    {
        if ((e.OriginalSource as FrameworkElement)?.DataContext is FileRow row) Open(row);
    }

    private void Open(FileRow row)
    {
        if (row.Entry.IsDirectory) Go(() => Open(row.Entry.Path), "Could not open the folder");
        else Go(() => FileViewer.Open(row.Entry, Reload), "Could not open " + row.Entry.Name);
    }

    private void OnKey(object sender, KeyEventArgs e)
    {
        if (e.Key == Key.Enter && Picked is [var row]) Open(row);
        else if (e.Key == Key.Back) OnUp(sender, e);
        else if (e.Key == Key.F5) Go(Reload, "Could not open the folder");
        else if (e.Key == Key.F2) OnRename(sender, e);
        else if (e.Key == Key.Delete) OnDelete(sender, e);
        else return;
        e.Handled = true;
    }

    private void OnMenu(object sender, ContextMenuEventArgs e)
    {
        var picked = Picked;
        if (picked.Length == 0)
        {
            e.Handled = true;
            return;
        }

        bool one = picked.Length == 1, file = one && !picked[0].Entry.IsDirectory;
        string kind = file ? Path.GetExtension(picked[0].Entry.Name).ToLowerInvariant() : "";
        void Offer(MenuItem item, bool on) => item.Visibility = on ? Visibility.Visible : Visibility.Collapsed;

        Offer(MenuView, one);
        Offer(MenuPlugin, kind is ".sprx" or ".prx");
        Offer(MenuProperties, one);
        Offer(MenuDownload, picked.All(p => !p.Entry.IsDirectory));
        Offer(MenuSend, kind == ".elf" || kind == ".bin" && !Session.IsPS5);
        Offer(MenuInstall, kind == ".pkg");
        Offer(MenuExtract, kind == ".zip");
        Offer(MenuChecksum, file);
        Offer(MenuCopy, one);
        Offer(MenuRename, one);
        Offer(MenuPath, one);
    }

    private void OnSize(object sender, SizeChangedEventArgs e)
    {
        var columns = ((GridView)Entries.View).Columns;
        columns[0].Width = Math.Max(160, e.NewSize.Width - columns.Skip(1).Sum(c => c.Width) - 24);
    }

    private void OnUpload(object sender, RoutedEventArgs e)
    {
        var picker = new OpenFileDialog { Multiselect = true };
        if (picker.ShowDialog() == true) Upload(picker.FileNames);
    }

    private void OnDropFiles(object sender, DragEventArgs e)
    {
        if (e.Data.GetData(DataFormats.FileDrop) is string[] files) Upload(files);
    }

    private void Upload(string[] files) => Go(async () =>
    {
        var plain = files.Where(File.Exists).ToArray();
        if (plain.Length < files.Length) Shell.Toast("Folders are left out", "Zip a folder, upload it, then extract it here.", Tone.Warn);
        if (plain.Length == 0) return;

        var there = Entries.Items.Cast<FileRow>().Select(r => r.Entry.Name).ToHashSet();
        var clash = plain.Select(f => Path.GetFileName(f)!).Where(there.Contains).ToArray();
        if (clash.Length > 0 && !await Shell.Ask("Replace what is there?", string.Join(", ", clash), "Replace", true)) return;

        string target = folder;
        foreach (string file in plain)
        {
            Summary.Text = "Uploading " + Path.GetFileName(file);
            await Session.Api.UploadFile(file, (target == "/" ? "" : target) + "/" + Path.GetFileName(file));
        }
        Shell.Toast(plain.Length == 1 ? "Uploaded" : $"Uploaded {plain.Length} files", target);
        await Reload();
    }, "Could not upload");

    private void OnDownload(object sender, RoutedEventArgs e)
    {
        var files = Picked.Where(p => !p.Entry.IsDirectory).ToArray();
        if (files.Length == 0) return;

        Func<FileRow, string> target;
        if (files.Length == 1)
        {
            var picker = new SaveFileDialog { FileName = files[0].Entry.Name };
            if (picker.ShowDialog() != true) return;
            target = _ => picker.FileName;
        }
        else
        {
            var picker = new OpenFolderDialog();
            if (picker.ShowDialog() != true) return;
            target = f => Path.Combine(picker.FolderName, Path.GetFileName(f.Entry.Name));
        }

        Go(async () =>
        {
            foreach (var file in files) await Session.Api.DownloadFile(file.Entry.Path, target(file));
            Shell.Toast(files.Length == 1 ? "Downloaded" : $"Downloaded {files.Length} files", files[0].Entry.Name);
        }, "Could not download");
    }

    private void OnNewFolder(object sender, RoutedEventArgs e) => Go(async () =>
    {
        var values = await Shell.Prompt("New folder", "In " + folder, "Create", new Field("Name"));
        if (values == null || values[0].Trim().Length == 0) return;
        await Session.Api.MakeDirectory(Child(values[0].Trim()));
        await Reload();
    }, "Could not make the folder");

    private void OnFetch(object sender, RoutedEventArgs e) => Go(async () =>
    {
        var values = await Shell.Prompt("Download to this folder", "The console fetches the file itself. It does not check https certificates.", "Download",
            new Field("Web address", Hint: "https://example.com/file.zip"), new Field("File name", Hint: "Taken from the address"));
        if (values == null || values[0].Trim().Length == 0) return;

        string url = values[0].Trim(), name = values[1].Trim();
        if (name.Length == 0 && Uri.TryCreate(url, UriKind.Absolute, out var address))
            name = Uri.UnescapeDataString(address.Segments[^1]).Trim('/');
        if (name.Length == 0 || name.Contains('/')) throw new InvalidOperationException("Give the file a name.");

        followed.Add((await Session.Api.StartFetch(url, Child(name))).Id);
    }, "Could not start the download");

    private void OnExtract(object sender, RoutedEventArgs e) => Go(async () =>
    {
        if (Picked is not [var row]) return;
        var values = await Shell.Prompt("Extract " + row.Entry.Name, "", "Extract",
            new Field("To folder", Child(Path.GetFileNameWithoutExtension(row.Entry.Name))),
            new Field("Files that are already there", "Stop", Choices: ["Stop", "Replace"]));
        if (values == null) return;
        followed.Add((await Session.Api.StartExtract(row.Entry.Path, values[0].Trim(), values[1] == "Replace")).Id);
    }, "Could not extract");

    private void OnChecksum(object sender, RoutedEventArgs e) => Go(async () =>
    {
        if (Picked is not [var row]) return;
        var sums = await Session.Api.GetChecksums(row.Entry.Path);
        string text = $"CRC32  {sums.Crc32}\nMD5  {sums.Md5}\nSHA-256  {sums.Sha256}";
        if (await Shell.Ask(row.Entry.Name, text, "Copy")) Shell.Copy(text, "Checksums");
    }, "Could not work out the checksums");

    private void OnCopyTo(object sender, RoutedEventArgs e) => Go(async () =>
    {
        if (Picked is not [var row]) return;
        var values = await Shell.Prompt("Copy " + row.Entry.Name, "", "Copy", new Field("To", row.Entry.Path));
        if (values == null || values[0].Trim() == row.Entry.Path) return;
        followed.Add((await Session.Api.StartCopy(row.Entry.Path, values[0].Trim())).Id);
    }, "Could not copy");

    private void OnRename(object sender, RoutedEventArgs e) => Go(async () =>
    {
        if (Picked is not [var row]) return;
        var values = await Shell.Prompt("Rename or move", "", "Save", new Field("New path", row.Entry.Path));
        if (values == null || values[0].Trim() == row.Entry.Path) return;
        await Session.Api.RenamePath(row.Entry.Path, values[0].Trim());
        await Reload();
    }, "Could not rename");

    private void OnDelete(object sender, RoutedEventArgs e) => Go(async () =>
    {
        var rows = Picked;
        if (rows.Length == 0) return;
        string what = rows.Length == 1 ? rows[0].Entry.Name : $"{rows.Length} items";
        if (!await Shell.Ask($"Delete {what}?", "Folders go with everything in them. This cannot be undone.", "Delete", true)) return;

        foreach (var row in rows) await Session.Api.DeletePath(row.Entry.Path);
        await Reload();
    }, "Could not delete");

    private void OnCopyPath(object sender, RoutedEventArgs e)
    {
        if (Picked is [var row]) Shell.Copy(row.Entry.Path, "Path");
    }

    private void OnSendPayload(object sender, RoutedEventArgs e) => Go(async () =>
    {
        if (Picked is not [var row]) return;
        await Session.Api.RunPayload(row.Entry.Path);
        Shell.Toast("Payload sent", row.Entry.Name);
    }, "Could not send the payload");

    private void OnInstall(object sender, RoutedEventArgs e) => Go(async () =>
    {
        if (Picked is not [var row]) return;
        await Session.Api.InstallPackage(row.Entry.Path);
        Shell.Toast("Installing", row.Entry.Name + ". Progress is under Payloads.");
    }, "Could not install");

    private void OnCancelJob(object sender, RoutedEventArgs e)
    {
        var job = (JobRow)((FrameworkElement)sender).DataContext;
        Shell.Run(sender, () => Session.Api.CancelCopy(job.Id), "Could not cancel");
    }
}
