using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using System.Reflection;
using System.Text.Json;
using System.Threading.Tasks;

namespace NexusFramework
{
    public partial class Library
    {
        public Definitions.TargetInfo Target { get; } = new Definitions.TargetInfo();

        public List<Definitions.ProcessList> ProcessList { get; set; } = new List<Definitions.ProcessList>();

        public Definitions.ProcessInfo Process { get; } = new Definitions.ProcessInfo();

        public Definitions.Versioning LibraryVersion { get; } = new Definitions.Versioning();

        public Definitions.Versioning APIVersion { get; } = new Definitions.Versioning();

        public Library()
        {
            Assembly assembly = Assembly.GetExecutingAssembly();

            string version = assembly.GetCustomAttribute<AssemblyInformationalVersionAttribute>()?
                .InformationalVersion
                .Split(new[] { '+', 'b' }, StringSplitOptions.RemoveEmptyEntries)
                .FirstOrDefault() ?? "0.0";

            var versionParts = version.Split('.');
            if (versionParts.Length >= 2 &&
                float.TryParse($"{versionParts[0]}.{versionParts[1]}", NumberStyles.Float, CultureInfo.InvariantCulture, out float v))
                LibraryVersion.Version = v;
            else
                LibraryVersion.Version = 0f;

            string fileVersion = assembly.GetCustomAttribute<AssemblyFileVersionAttribute>()?.Version ?? "0";
            int.TryParse(fileVersion.Split('.').Last(), NumberStyles.Integer, CultureInfo.InvariantCulture, out int build);
            LibraryVersion.BuildNumber = build;

            string? buildDate = assembly.GetCustomAttributes<AssemblyMetadataAttribute>()
                .FirstOrDefault(a => a.Key == "BuildDate")?.Value;

            LibraryVersion.BuildDate = DateTime.TryParse(buildDate, CultureInfo.InvariantCulture, DateTimeStyles.None, out DateTime date)
                ? date.ToString("MMMM d yyyy", CultureInfo.InvariantCulture)
                : string.Empty;
        }

        internal void UpdateTargetIPAddress(string? address = null)
        {
            if (!string.IsNullOrWhiteSpace(address))
                Target.IP = address!;
        }

        internal void ThrowIfNotConnected()
        {
            if (!Target.Connected)
                throw new TargetNotConnectedException();
        }

        internal void ThrowIfVersionMismatch()
        {
            if (APIVersion.Version != LibraryVersion.Version)
                throw new NexusFrameworkException(
                    $"Library/API mismatch: library v{LibraryVersion.Version:F2}, API v{APIVersion.Version:F2}. Use matching versions.");
        }

        private void EnsureReady()
        {
            ThrowIfNotConnected();
            ThrowIfVersionMismatch();
        }

        private async Task<T> SendConnectedAsync<T>(Func<Task<T>> send)
        {
            EnsureReady();

            try
            {
                return await send().ConfigureAwait(false);
            }
            catch (NexusApiException ex) when (ex.Code == Definitions.ApiErrorCode.NotConnected && Target.Connected)
            {
                await GetAPIVersioning().ConfigureAwait(false);
                ThrowIfVersionMismatch();
                await Utilities.RequestJsonAsync(Target, "connect").ConfigureAwait(false);

                return await send().ConfigureAwait(false);
            }
        }

        private Task<JsonElement> CallAsync(string command, string? query = null, TimeSpan? timeout = null)
            => SendConnectedAsync(() => Utilities.RequestJsonAsync(Target, command, query, timeout));

        private async Task<string> CallTextAsync(string command, string? query = null, TimeSpan? timeout = null)
            => Utilities.AsText(await CallAsync(command, query, timeout).ConfigureAwait(false));

        private Task<byte[]> CallBytesAsync(string command, string? query = null, TimeSpan? timeout = null)
            => SendConnectedAsync(() => Utilities.RequestBytesAsync(Target, command, query, timeout));

        private Task<JsonElement> PostAsync(string command, object body, TimeSpan? timeout = null)
            => SendConnectedAsync(() => Utilities.PostJsonAsync(Target, command, body, timeout));

        private Task<JsonElement> UploadAsync(string command, string? query, byte[] data, TimeSpan? timeout = null)
            => SendConnectedAsync(() => Utilities.UploadAsync(Target, command, query, data, timeout));

        private static JsonElement RequireObject(JsonElement response, string command)
            => response.ValueKind == JsonValueKind.Object
                ? response
                : throw new InvalidResponseException($"'{command}' returned no result.");
    }
}
