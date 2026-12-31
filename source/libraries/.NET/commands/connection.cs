using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Net.Http;
using System.Net.Sockets;
using System.Text.Json;
using System.Threading.Tasks;

namespace NexusFramework
{
    public partial class Library
    {
        public async Task<bool> IsRunning(string? address = null)
        {
            UpdateTargetIPAddress(address);

            if (!await Utilities.IsPortOpenAsync(Target.IP, Utilities.ApiPort, 1000).ConfigureAwait(false))
                return false;

            try
            {
                await Utilities.RequestJsonAsync(Target, "status", timeout: TimeSpan.FromSeconds(5)).ConfigureAwait(false);
                return true;
            }
            catch (NexusApiException)
            {
                return true;
            }
            catch (Exception ex) when (ex is HttpRequestException || ex is NexusFrameworkException ||
                                       ex is IOException || ex is SocketException || ex is OperationCanceledException)
            {
                return false;
            }
        }

        public async Task Connect(string? address = null)
        {
            UpdateTargetIPAddress(address);

            await GetAPIVersioning().ConfigureAwait(false);
            await Utilities.RequestJsonAsync(Target, "connect").ConfigureAwait(false);

            Target.Connected = true;
        }

        public async Task Disconnect(string? address = null, bool unload = false, bool clearTarget = true)
        {
            UpdateTargetIPAddress(address);
            ThrowIfNotConnected();

            StopDebugEventListener();

            await Utilities.RequestJsonAsync(Target, "disconnect").ConfigureAwait(false);

            if (unload)
                await Unload(address).ConfigureAwait(false);

            Target.Connected = false;

            if (clearTarget)
                Target.Clear();

            Process.Clear();
        }

        public async Task Unload(string? address = null, bool clearTarget = true)
        {
            UpdateTargetIPAddress(address);
            EnsureReady();

            await UnloadCore(clearTarget).ConfigureAwait(false);
        }

        private async Task UnloadCore(bool clearTarget)
        {
            StopDebugEventListener();

            try
            {
                await Utilities.RequestJsonAsync(Target, "unload").ConfigureAwait(false);
            }
            catch (NexusApiException ex) when (ex.Code == Definitions.ApiErrorCode.NotConnected)
            {
                await Utilities.RequestJsonAsync(Target, "connect").ConfigureAwait(false);
                await Utilities.RequestJsonAsync(Target, "unload").ConfigureAwait(false);
            }

            Target.Connected = false;

            if (clearTarget)
                Target.Clear();

            Process.Clear();
        }

        public async Task<Definitions.Ps4DebugServer> GetPs4DebugServer()
            => ParsePs4DebugServer(await CallAsync("ps4debug_server").ConfigureAwait(false));

        public async Task<Definitions.Ps4DebugServer> SetPs4DebugServer(bool enabled, bool remember = true)
            => ParsePs4DebugServer(await CallAsync("ps4debug_server",
                Utilities.Query(("enabled", enabled), ("remember", remember))).ConfigureAwait(false));

        private static Definitions.Ps4DebugServer ParsePs4DebugServer(System.Text.Json.JsonElement json) => new Definitions.Ps4DebugServer
        {
            Enabled = Json.Bool(json, "ENABLED"),
            Port = Json.Int(json, "PORT"),
            Listening = Json.Bool(json, "LISTENING"),
            Frame4Port = Json.Int(json, "FRAME4_PORT"),
            Frame4Listening = Json.Bool(json, "FRAME4_LISTENING"),
            Clients = Json.Int(json, "CLIENTS"),
        };

        public async Task SendPayload(string address, string? path = null)
        {
            UpdateTargetIPAddress(address);
            string host = Target.IP;

            bool isPS5 = await Utilities.IsLoaderListeningAsync(host, 9028).ConfigureAwait(false);

            string payload = string.IsNullOrEmpty(path) ? (isPS5 ? "nexus-ps5.elf" : "nexus-ps4.elf") : path!;
            bool isBin = payload.EndsWith(".bin", StringComparison.OrdinalIgnoreCase);

            if (isBin && isPS5)
                throw new ArgumentException($"{Path.GetFileName(payload)} is a BIN payload, which only runs on the PS4. The PS5 takes ELF files.", nameof(path));

            int port = isBin ? 9090 : 9021;

            if (!await Utilities.IsLoaderListeningAsync(host, port).ConfigureAwait(false))
                throw new PayloadLoaderNotFoundException(host,
                    $"No payload loader is listening on {host}: {Path.GetFileName(payload)} needs " +
                    $"{(isBin ? "a BIN loader (port 9090)" : "an ELF loader (port 9021)")}. " +
                    "Start the loader on the console and try again.");

            if (!string.IsNullOrEmpty(path) && !File.Exists(path))
                throw new FileNotFoundException($"The payload file {path} does not exist.", path);

            if (await IsRunning(address).ConfigureAwait(false))
                await UnloadCore(false).ConfigureAwait(false);

            await Utilities.SendPayloadAsync(host, port, payload).ConfigureAwait(false);
        }

        internal async Task GetAPIVersioning()
        {
            var json = await Utilities.RequestJsonAsync(Target, "version").ConfigureAwait(false);

            APIVersion.Version = Json.Float(json, "VERSION");
            APIVersion.BuildNumber = Json.Int(json, "NUMBER");
            APIVersion.BuildDate = Json.Str(json, "DATE");
        }
    }
}
