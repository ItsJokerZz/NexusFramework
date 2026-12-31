using System;
using System.Collections.Generic;
using System.IO;
using System.Text.Json;
using System.Threading.Tasks;
using static NexusFramework.Definitions;

namespace NexusFramework
{
    public partial class Library
    {
        private static readonly TimeSpan LoaderTimeout = TimeSpan.FromMinutes(2);

        public async Task<int> RunPayload(string consolePath, int? port = null)
        {
            var json = await CallAsync("send_payload", Utilities.Query(("path", consolePath), ("port", port)),
                                       LoaderTimeout).ConfigureAwait(false);
            return Json.Int(json, "PORT");
        }

        public async Task<int> RunPayload(byte[] payload, int? port = null)
        {
            if (payload == null)
                throw new ArgumentNullException(nameof(payload));
            if (payload.Length == 0 || payload.Length > UploadLimit)
                throw new ArgumentException("A payload is between 1 byte and 64MB.", nameof(payload));

            var json = await UploadAsync("send_payload", Utilities.Query(("port", port)), payload,
                                         LoaderTimeout).ConfigureAwait(false);
            return Json.Int(json, "PORT");
        }

        public async Task<PackageInstall> InstallPackage(string source, string? name = null, bool overwrite = false)
        {
            if (string.IsNullOrWhiteSpace(source))
                throw new ArgumentException("A link or a console path is required.", nameof(source));

            bool isLink = source.StartsWith("http://", StringComparison.OrdinalIgnoreCase) ||
                          source.StartsWith("https://", StringComparison.OrdinalIgnoreCase);

            return ReadInstall(await CallAsync("install_pkg",
                Utilities.Query((isLink ? "url" : "path", source), ("name", name),
                                ("overwrite", overwrite ? true : (bool?)null)), LoaderTimeout).ConfigureAwait(false));
        }

        public Task<PackageInstall> PauseInstall(int id) => ControlInstall(id, "pause");

        public Task<PackageInstall> ResumeInstall(int id) => ControlInstall(id, "resume");

        public Task<PackageInstall> CancelInstall(int id) => ControlInstall(id, "cancel");

        private async Task<PackageInstall> ControlInstall(int id, string action)
            => ReadInstall(await CallAsync("install_control",
                Utilities.Query(("id", id), ("action", action)), LoaderTimeout).ConfigureAwait(false));

        public Task UninstallApp(string titleId, bool updateOnly = false)
            => CallAsync("uninstall_app", Utilities.Query(("tid", titleId), ("update", updateOnly)), TimeSpan.FromMinutes(2));

        public async Task<List<PackageInstall>> GetInstalls()
            => Json.List(await CallAsync("install_status").ConfigureAwait(false), "LIST", ReadInstall);

        public async Task<PackageInstall> GetInstall(int id)
            => ReadInstall(await CallAsync("install_status", Utilities.Query(("id", id))).ConfigureAwait(false));

        private static PackageInstall ReadInstall(JsonElement item) => new PackageInstall
        {
            Id = Json.Int(item, "ID"),
            Name = Json.Str(item, "NAME"),
            Source = Json.Str(item, "SOURCE"),
            ContentId = Json.Str(item, "CONTENT_ID"),
            State = Enum.TryParse(Json.Str(item, "STATE"), true, out InstallState state) ? state : InstallState.Unknown,
            Done = Json.ULong(item, "DONE"),
            Total = Json.ULong(item, "TOTAL"),
            Error = Json.OptionalStr(item, "ERROR_TEXT"),
        };
    }
}
