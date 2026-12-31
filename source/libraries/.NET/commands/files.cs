using System;
using System.Collections.Generic;
using System.IO;
using System.Text.Json;
using System.Threading;
using System.Threading.Tasks;

namespace NexusFramework
{
    public partial class Library
    {
        private const long UploadLimit = 64L * 1024 * 1024;
        private const int CopyPollMs = 500;
        private static readonly TimeSpan WalkTimeout = TimeSpan.FromSeconds(30);

        public async Task<List<Definitions.FileEntry>> ListDirectory(string path = "/")
        {
            var json = await CallAsync("list_dir", Utilities.Query(("path", path))).ConfigureAwait(false);

            string folder = Json.Str(json, "PATH", path);
            string prefix = folder == "/" ? "" : folder;

            return Json.List(json, "ENTRIES", item =>
            {
                string name = Json.Str(item, "NAME");
                return new Definitions.FileEntry
                {
                    Name = name,
                    Path = prefix + "/" + name,
                    IsDirectory = Json.Str(item, "TYPE") == "dir",
                    IsLink = Json.Bool(item, "LINK"),
                    Size = Json.ULong(item, "SIZE"),
                    Modified = DateTimeOffset.FromUnixTimeSeconds(Json.Long(item, "MTIME")).LocalDateTime,
                    Mode = Json.UInt(item, "MODE"),
                };
            });
        }

        public Task<byte[]> ReadFile(string path, ulong offset = 0, ulong? length = null)
            => CallBytesAsync("download_file",
                Utilities.Query(("path", path), ("offset", offset == 0 ? null : (object)offset), ("length", length)),
                TimeSpan.FromMinutes(10));

        public async Task<string> DownloadFile(string consolePath, string localPath)
        {
            byte[] data = await ReadFile(consolePath).ConfigureAwait(false);
            await Utilities.WriteFileAsync(localPath, data).ConfigureAwait(false);
            return localPath;
        }

        public async Task UploadFile(string localPath, string consolePath)
        {
            EnsureReady();

            if (new FileInfo(localPath).Length > UploadLimit)
                throw new InvalidOperationException($"{Path.GetFileName(localPath)} is over the 64MB upload limit.");

            byte[] data = await Utilities.ReadFileAsync(localPath).ConfigureAwait(false);

            var response = await UploadAsync("upload_file", Utilities.Query(("path", consolePath)), data,
                TimeSpan.FromMinutes(2)).ConfigureAwait(false);

            ulong saved = Json.ULong(response, "SIZE");
            if (saved != (ulong)data.Length)
                throw new IOException($"Upload of {consolePath} incomplete: {saved} of {data.Length} bytes.");
        }

        public async Task<ulong> DeletePath(string path)
        {
            var json = await CallAsync("delete_path", Utilities.Query(("path", path)), TimeSpan.FromMinutes(2)).ConfigureAwait(false);
            return Json.ULong(json, "FILES");
        }

        public async Task RenamePath(string from, string to)
        {
            await CallAsync("rename_path", Utilities.Query(("from", from), ("to", to))).ConfigureAwait(false);
        }

        public async Task MakeDirectory(string path)
        {
            await CallAsync("make_dir", Utilities.Query(("path", path))).ConfigureAwait(false);
        }

        public async Task<Definitions.FileCopy> StartCopy(string from, string to)
            => ParseCopy(await CallAsync("copy_path", Utilities.Query(("from", from), ("to", to))).ConfigureAwait(false));

        public async Task<Definitions.FileCopy> GetCopy(int id)
            => ParseCopy(await CallAsync("copy_status", Utilities.Query(("id", id))).ConfigureAwait(false));

        public async Task<List<Definitions.FileCopy>> GetCopies()
            => Json.List(await CallAsync("copy_status").ConfigureAwait(false), "LIST", ParseCopy);

        public Task CancelCopy(int id)
            => CallAsync("copy_cancel", Utilities.Query(("id", id)));

        public async Task CopyPath(string from, string to, IProgress<Definitions.FileCopy>? progress = null,
                                   CancellationToken cancel = default)
            => await FinishJob(await StartCopy(from, to).ConfigureAwait(false), progress, cancel).ConfigureAwait(false);

        public async Task<Definitions.FileCopy> StartChecksum(string path)
            => ParseCopy(await CallAsync("hash_file", Utilities.Query(("path", path))).ConfigureAwait(false));

        public async Task<Definitions.FileChecksums> GetChecksums(string path, IProgress<Definitions.FileCopy>? progress = null,
                                                                  CancellationToken cancel = default)
        {
            var job = await FinishJob(await StartChecksum(path).ConfigureAwait(false), progress, cancel).ConfigureAwait(false);
            return job.Checksums ?? throw new IOException($"No checksums came back for {path}.");
        }

        public async Task<Definitions.FileCopy> StartExtract(string zip, string folder, bool overwrite = false)
            => ParseCopy(await CallAsync("extract_zip",
                Utilities.Query(("from", zip), ("to", folder), ("overwrite", overwrite))).ConfigureAwait(false));

        public async Task<Definitions.FileCopy> ExtractZip(string zip, string folder, bool overwrite = false,
                                                           IProgress<Definitions.FileCopy>? progress = null,
                                                           CancellationToken cancel = default)
            => await FinishJob(await StartExtract(zip, folder, overwrite).ConfigureAwait(false), progress, cancel).ConfigureAwait(false);

        public async Task<Definitions.FileCopy> StartFetch(string url, string path, bool overwrite = false)
            => ParseCopy(await CallAsync("fetch_url",
                Utilities.Query(("url", url), ("to", path), ("overwrite", overwrite))).ConfigureAwait(false));

        public async Task<Definitions.FileCopy> FetchUrl(string url, string path, bool overwrite = false,
                                                         IProgress<Definitions.FileCopy>? progress = null,
                                                         CancellationToken cancel = default)
            => await FinishJob(await StartFetch(url, path, overwrite).ConfigureAwait(false), progress, cancel).ConfigureAwait(false);

        public async Task<Definitions.FileCopy> FinishJob(Definitions.FileCopy job, IProgress<Definitions.FileCopy>? progress = null,
                                                          CancellationToken cancel = default)
        {
            while (job.Running)
            {
                if (cancel.IsCancellationRequested)
                {
                    await CancelCopy(job.Id).ConfigureAwait(false);
                    cancel.ThrowIfCancellationRequested();
                }

                progress?.Report(job);
                await Task.Delay(CopyPollMs).ConfigureAwait(false);
                job = await GetCopy(job.Id).ConfigureAwait(false);
            }

            progress?.Report(job);

            if (job.State == "error")
                throw new IOException(job.Error ?? $"The {job.Kind} of {job.From} failed.");
            if (job.State != "done")
                throw new OperationCanceledException($"The {job.Kind} of {job.From} was cancelled.");
            return job;
        }

        public async Task<(List<Definitions.FileEntry> Files, bool Complete)> FindFiles(string name, string path = "/", int max = 200)
        {
            var json = await CallAsync("find_files", Utilities.Query(("path", path), ("name", name), ("max", max)),
                WalkTimeout).ConfigureAwait(false);

            var files = Json.List(json, "LIST", item =>
            {
                string full = Json.Str(item, "PATH");
                return new Definitions.FileEntry
                {
                    Name = full.Substring(full.LastIndexOf('/') + 1),
                    Path = full,
                    IsDirectory = Json.Str(item, "TYPE") == "dir",
                    IsLink = Json.Str(item, "TYPE") == "link",
                    Size = Json.ULong(item, "SIZE"),
                    Modified = DateTimeOffset.FromUnixTimeSeconds(Json.Long(item, "MTIME")).LocalDateTime,
                    Mode = Json.UInt(item, "MODE"),
                };
            });

            return (files, Json.Bool(json, "COMPLETE"));
        }

        public async Task<Definitions.PathSize> GetPathSize(string path)
        {
            var json = await CallAsync("path_size", Utilities.Query(("path", path)), WalkTimeout).ConfigureAwait(false);

            return new Definitions.PathSize
            {
                Size = Json.ULong(json, "SIZE"),
                Files = Json.ULong(json, "FILES"),
                Folders = Json.ULong(json, "FOLDERS"),
                Complete = Json.Bool(json, "COMPLETE"),
            };
        }

        public async Task<ulong> SetPermissions(string path, string octalMode, bool recursive = false)
        {
            var json = await CallAsync("set_mode",
                Utilities.Query(("path", path), ("mode", octalMode), ("recursive", recursive)),
                TimeSpan.FromMinutes(2)).ConfigureAwait(false);

            return Json.ULong(json, "CHANGED");
        }

        private static Definitions.FileCopy ParseCopy(JsonElement json) => new Definitions.FileCopy
        {
            Id = Json.Int(json, "ID"),
            Kind = Json.Str(json, "KIND", "copy"),
            From = Json.Str(json, "FROM"),
            To = Json.Str(json, "TO"),
            State = Json.Str(json, "STATE"),
            Done = Json.ULong(json, "DONE"),
            Total = Json.ULong(json, "TOTAL"),
            Files = Json.ULong(json, "FILES"),
            Error = Json.Has(json, "ERROR_TEXT") ? Json.Str(json, "ERROR_TEXT") : null,
            LinksSkipped = Json.ULong(json, "LINKS_SKIPPED"),
            Checksums = !Json.Has(json, "SHA256") ? null : new Definitions.FileChecksums
            {
                Crc32 = Json.Str(json, "CRC32"),
                Md5 = Json.Str(json, "MD5"),
                Sha256 = Json.Str(json, "SHA256"),
            },
        };
    }
}
