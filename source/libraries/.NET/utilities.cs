using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Net;
using System.Net.Http;
using System.Net.Http.Headers;
using System.Net.Sockets;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.Json;
using System.Threading;
using System.Threading.Tasks;

namespace NexusFramework
{
    internal static class Utilities
    {
        internal const int ApiPort = 2567;

        internal static readonly TimeSpan DefaultTimeout = TimeSpan.FromSeconds(60);
        private static readonly TimeSpan ProbeTimeout = TimeSpan.FromSeconds(4);

        private const int MaxParallelRequests = 4;

        private const int MaxAttempts = 4;

        private static readonly SemaphoreSlim Gate = new SemaphoreSlim(MaxParallelRequests, MaxParallelRequests);

        private static readonly HttpClient Http = CreateClient();

        private static HttpClient CreateClient()
        {
            var handler = new HttpClientHandler
            {
                MaxConnectionsPerServer = MaxParallelRequests,
                AllowAutoRedirect = false,
                UseProxy = false,
                UseCookies = false,
            };

            return new HttpClient(handler) { Timeout = Timeout.InfiniteTimeSpan };
        }

        internal static async Task<JsonElement> RequestJsonAsync(Definitions.TargetInfo target, string command, string? query = null,
            TimeSpan? timeout = null, CancellationToken cancellationToken = default)
            => (await SendAsync(target, command, query, null, false, timeout, cancellationToken).ConfigureAwait(false)).Json;

        internal static async Task<byte[]> RequestBytesAsync(Definitions.TargetInfo target, string command, string? query = null,
            TimeSpan? timeout = null, CancellationToken cancellationToken = default)
            => (await SendAsync(target, command, query, null, true, timeout, cancellationToken).ConfigureAwait(false)).Bytes!;

        internal static async Task<JsonElement> PostJsonAsync(Definitions.TargetInfo target, string command, object body,
            TimeSpan? timeout = null, CancellationToken cancellationToken = default)
        {
            string json = JsonSerializer.Serialize(body);
            var reply = await SendAsync(target, command, null,
                () => new StringContent(json, Encoding.UTF8, "application/json"),
                false, timeout, cancellationToken).ConfigureAwait(false);
            return reply.Json;
        }

        internal static async Task<JsonElement> UploadAsync(Definitions.TargetInfo target, string command, string? query, byte[] data,
            TimeSpan? timeout = null, CancellationToken cancellationToken = default)
        {
            var reply = await SendAsync(target, command, query, () =>
            {
                var content = new ByteArrayContent(data);
                content.Headers.ContentType = new MediaTypeHeaderValue("application/octet-stream");
                return content;
            }, false, timeout, cancellationToken).ConfigureAwait(false);
            return reply.Json;
        }

        internal static string AsText(JsonElement response)
            => response.ValueKind == JsonValueKind.String || response.ValueKind == JsonValueKind.Number
                ? response.ToString()
                : response.GetRawText();

        private readonly struct Reply
        {
            public readonly JsonElement Json;
            public readonly byte[]? Bytes;

            public Reply(JsonElement json, byte[]? bytes)
            {
                Json = json;
                Bytes = bytes;
            }
        }

        private static async Task<Reply> SendAsync(Definitions.TargetInfo target, string command, string? query,
            Func<HttpContent>? content, bool wantBytes, TimeSpan? timeout, CancellationToken cancellationToken)
        {
            string url = $"http://{target.IP}:{ApiPort}/{command}" + (string.IsNullOrEmpty(query) ? "" : "?" + query);
            TimeSpan budget = timeout ?? DefaultTimeout;

            for (int attempt = 1; ; attempt++)
            {
                Reply? reply = await SendOnceAsync(target.IP, url, command, content, wantBytes, budget,
                    attempt < MaxAttempts, cancellationToken).ConfigureAwait(false);

                if (reply.HasValue)
                    return reply.Value;

                await Task.Delay(40 * attempt, cancellationToken).ConfigureAwait(false);
            }
        }

        private static async Task<Reply?> SendOnceAsync(string host, string url, string command, Func<HttpContent>? content,
            bool wantBytes, TimeSpan budget, bool retryIfBusy, CancellationToken cancellationToken)
        {
            await Gate.WaitAsync(cancellationToken).ConfigureAwait(false);

            using var deadline = CancellationTokenSource.CreateLinkedTokenSource(cancellationToken);

            try
            {
                deadline.CancelAfter(budget);

                using var request = new HttpRequestMessage(content == null ? HttpMethod.Get : HttpMethod.Post, url);
                request.Content = content?.Invoke();

                request.Headers.Add("X-Nexus-Library", "1");

                request.Headers.ConnectionClose = true;

                request.Headers.ExpectContinue = false;

                using var response = await Http.SendAsync(request, deadline.Token).ConfigureAwait(false);

                int status = (int)response.StatusCode;
                bool isJson = string.Equals(response.Content.Headers.ContentType?.MediaType,
                                            "application/json", StringComparison.OrdinalIgnoreCase);

                if (response.StatusCode == HttpStatusCode.ServiceUnavailable && retryIfBusy)
                    return null;

                if (!isJson)
                {
                    if (!response.IsSuccessStatusCode)
                        throw new InvalidResponseException(
                            $"'{command}' answered HTTP {status} {response.ReasonPhrase} without the payload's JSON error.");

                    if (wantBytes)
                        return new Reply(default, await response.Content.ReadAsByteArrayAsync().ConfigureAwait(false));
                }

                string text = await response.Content.ReadAsStringAsync().ConfigureAwait(false);
                JsonElement body = ParseEnvelope(text, command);

                if (body.ValueKind == JsonValueKind.Object && body.TryGetProperty("ERROR", out JsonElement errorEl))
                {
                    int code = errorEl.ValueKind == JsonValueKind.Number && errorEl.TryGetInt32(out int c) ? c : -1;

                    if (code == (int)Definitions.ApiErrorCode.TargetBusy && retryIfBusy)
                        return null;

                    string message = body.TryGetProperty("MESSAGE", out JsonElement msgEl) && msgEl.ValueKind == JsonValueKind.String
                        ? msgEl.GetString() ?? errorEl.ToString()
                        : errorEl.ToString();

                    string detail = body.TryGetProperty("DETAIL", out JsonElement detailEl) && detailEl.ValueKind == JsonValueKind.String
                        ? detailEl.GetString() ?? ""
                        : "";

                    throw NexusApiException.Create((Definitions.ApiErrorCode)code, message, detail, command, status);
                }

                if (!response.IsSuccessStatusCode)
                    throw new InvalidResponseException($"'{command}' answered HTTP {status} {response.ReasonPhrase}.");

                if (wantBytes)
                    throw new InvalidResponseException($"'{command}' answered with JSON where data was expected.");

                return new Reply(body, null);
            }
            catch (OperationCanceledException) when (!cancellationToken.IsCancellationRequested)
            {
                throw new NexusTimeoutException(command, budget);
            }
            catch (Exception ex) when (ex is HttpRequestException || ex is IOException || ex is SocketException)
            {
                if (deadline.IsCancellationRequested && !cancellationToken.IsCancellationRequested)
                    throw new NexusTimeoutException(command, budget);

                cancellationToken.ThrowIfCancellationRequested();
                throw ConnectionFailure(host, ApiPort, command, ex);
            }
            finally
            {
                Gate.Release();
            }
        }

        internal static NexusConnectionException ConnectionFailure(string host, int port, string command, Exception ex)
        {
            SocketException? socket = null;
            for (Exception? e = ex; e != null && socket == null; e = e.InnerException)
                socket = e as SocketException;

            string where = $"{host}:{port}";
            string what;
            bool mayHaveRun;

            switch (socket?.SocketErrorCode)
            {
                case SocketError.ConnectionRefused:
                    what = $"connection refused: nothing is listening on {where} (is the payload running?)";
                    mayHaveRun = false;
                    break;
                case SocketError.HostUnreachable:
                case SocketError.NetworkUnreachable:
                case SocketError.HostDown:
                case SocketError.NetworkDown:
                    what = $"{host} is unreachable (check the console's IP address and that it is on the network)";
                    mayHaveRun = false;
                    break;
                case SocketError.TimedOut:
                    what = $"the connection to {where} timed out (is the console on and reachable?)";
                    mayHaveRun = false;
                    break;
                case SocketError.HostNotFound:
                case SocketError.NoData:
                case SocketError.TryAgain:
                    what = $"'{host}' could not be resolved to an address";
                    mayHaveRun = false;
                    break;
                case SocketError.ConnectionReset:
                case SocketError.ConnectionAborted:
                case SocketError.Shutdown:
                    what = $"the connection to {where} was reset before the reply arrived " +
                           "(the payload may have crashed, restarted or been unloaded)";
                    mayHaveRun = true;
                    break;
                case SocketError code:
                    what = $"network error talking to {where}: {code} ({socket!.Message})";
                    mayHaveRun = true;
                    break;
                default:
                    what = $"the connection to {where} closed before the whole reply arrived ({ex.Message})";
                    mayHaveRun = true;
                    break;
            }

            return new NexusConnectionException(host, port, command, $"'{command}' failed: {what}.",
                socket?.SocketErrorCode, mayHaveRun, ex);
        }

        private static JsonElement ParseEnvelope(string text, string command)
        {
            if (string.IsNullOrWhiteSpace(text))
                throw new InvalidResponseException($"'{command}' answered with an empty body.");

            JsonDocument doc;

            try
            {
                doc = JsonDocument.Parse(text);
            }
            catch (JsonException ex)
            {
                throw new InvalidJsonException($"'{command}' answered with invalid JSON.", ex);
            }

            using (doc)
            {
                if (doc.RootElement.ValueKind != JsonValueKind.Object ||
                    !doc.RootElement.TryGetProperty("RESPONSE", out JsonElement response))
                    throw new InvalidResponseException($"'{command}' answered without a RESPONSE.");

                return response.Clone();
            }
        }

        private const int FileBufferSize = 81920;

        internal static async Task<byte[]> ReadFileAsync(string path)
        {
            using var file = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read, FileBufferSize, useAsync: true);
            using var data = new MemoryStream();
            await file.CopyToAsync(data).ConfigureAwait(false);
            return data.ToArray();
        }

        internal static async Task WriteFileAsync(string path, byte[] data)
        {
            using var file = new FileStream(path, FileMode.Create, FileAccess.Write, FileShare.Read, FileBufferSize, useAsync: true);
            await file.WriteAsync(data, 0, data.Length).ConfigureAwait(false);
        }

        internal static string Query(params (string key, object? value)[] pairs)
        {
            var sb = new StringBuilder();

            foreach (var (key, value) in pairs)
            {
                if (value == null)
                    continue;

                string text = value switch
                {
                    bool b => b ? "1" : "0",
                    IFormattable f => f.ToString(null, CultureInfo.InvariantCulture),
                    _ => value.ToString() ?? ""
                };

                if (sb.Length > 0)
                    sb.Append('&');

                sb.Append(Uri.EscapeDataString(key)).Append('=').Append(Uri.EscapeDataString(text));
            }

            return sb.ToString();
        }

        internal static (string, object?) Proc(Definitions.ProcessTarget? process)
            => (process?.Key ?? "pid", process?.Value);

        internal static void AddProc(IDictionary<string, string> body, Definitions.ProcessTarget? process)
        {
            if (process != null)
                body[process.Key] = process.Value;
        }

        internal static string Hex(ulong value) => "0x" + value.ToString("X", CultureInfo.InvariantCulture);

        internal static string ToHex(byte[] bytes)
        {
            const string Digits = "0123456789abcdef";
            var chars = new char[bytes.Length * 2];

            for (int i = 0; i < bytes.Length; i++)
            {
                chars[i * 2] = Digits[bytes[i] >> 4];
                chars[i * 2 + 1] = Digits[bytes[i] & 0xF];
            }

            return new string(chars);
        }

        internal const int MaxHexDataBytes = (int)((MaxBodyBytes - 64 * 1024) / 2);

        internal const long MaxBodyBytes = 64L * 1024 * 1024;

        internal static void CheckHexDataSize(long length, string paramName, string what)
        {
            if (length > MaxHexDataBytes)
                throw new ArgumentException(
                    $"{what} is {length:N0} bytes; one request carries at most {MaxHexDataBytes:N0} bytes " +
                    "(about 32MB): the data travels as hex in the payload's 64MB request body.", paramName);
        }

        internal static byte[] FromHex(string hex)
        {
            var bytes = new byte[hex.Length / 2];
            for (int i = 0; i < bytes.Length; i++)
                bytes[i] = Convert.ToByte(hex.Substring(i * 2, 2), 16);
            return bytes;
        }

        internal static byte[] StructureToBytes(object value)
        {
            int size = Marshal.SizeOf(value);
            byte[] bytes = new byte[size];
            IntPtr ptr = Marshal.AllocHGlobal(size);

            try
            {
                Marshal.StructureToPtr(value, ptr, false);
                Marshal.Copy(ptr, bytes, 0, size);
            }
            finally
            {
                Marshal.FreeHGlobal(ptr);
            }

            return bytes;
        }

        internal static async Task<bool> IsPortOpenAsync(string host, int port, int timeoutMs)
        {
            try
            {
                using var client = new TcpClient();
                Task connect = client.ConnectAsync(host, port);

                if (await Task.WhenAny(connect, Task.Delay(timeoutMs)).ConfigureAwait(false) != connect)
                {
                    Observe(connect);
                    return false;
                }

                await connect.ConfigureAwait(false);
                return client.Connected;
            }
            catch
            {
                return false;
            }
        }

        internal static async Task<JsonElement> ProbeAsync(string host, string command)
        {
            try
            {
                using var deadline = new CancellationTokenSource(ProbeTimeout);
                using var response = await Http.GetAsync($"http://{host}:{ApiPort}/{command}", deadline.Token).ConfigureAwait(false);
                string text = await response.Content.ReadAsStringAsync().ConfigureAwait(false);
                using var document = JsonDocument.Parse(text);
                return Json.Get(document.RootElement, "RESPONSE").Clone();
            }
            catch (Exception ex) when (ex is HttpRequestException || ex is OperationCanceledException ||
                                       ex is JsonException || ex is IOException || ex is InvalidOperationException)
            {
                return default;
            }
        }

        internal static async Task<bool> IsLoaderListeningAsync(string host, int port)
        {
            if (port != 9090)
                return await IsPortOpenAsync(host, port, 1000).ConfigureAwait(false);

            try
            {
                using var cts = new CancellationTokenSource(TimeSpan.FromSeconds(3));
                using var response = await Http.GetAsync($"http://{host}:{port}", cts.Token).ConfigureAwait(false);
                return true;
            }
            catch
            {
                return false;
            }
        }

        internal static void Observe(Task task)
            => task.ContinueWith(t => _ = t.Exception, CancellationToken.None,
                                 TaskContinuationOptions.OnlyOnFaulted | TaskContinuationOptions.ExecuteSynchronously,
                                 TaskScheduler.Default);

        private static readonly HashSet<string> EmbeddedPayloads = new HashSet<string>(StringComparer.Ordinal)
        {
            "elfldr-ps4.elf", "elfldr-ps5.elf", "nexus-ps4.elf", "nexus-ps5.elf"
        };

        internal static async Task SendPayloadAsync(string host, int port, string payload)
        {
            if (string.IsNullOrEmpty(payload))
                throw new ArgumentNullException(nameof(payload));

            byte[] data;

            if (EmbeddedPayloads.Contains(payload))
                data = GetResourceBytes(payload);
            else if (File.Exists(payload))
                data = File.ReadAllBytes(payload);
            else
                throw new FileNotFoundException("Payload not found.", payload);

            Debug.WriteLine($"[SendPayload] {payload} ({data.Length} bytes) to {host}:{port}");

            try
            {
                using var client = new TcpClient();
                await client.ConnectAsync(host, port).ConfigureAwait(false);

                using NetworkStream stream = client.GetStream();
                await stream.WriteAsync(data, 0, data.Length).ConfigureAwait(false);
                await stream.FlushAsync().ConfigureAwait(false);
            }
            catch (Exception ex) when (ex is SocketException || ex is IOException)
            {
                throw ConnectionFailure(host, port, "send_payload", ex);
            }
        }

        private static byte[] GetResourceBytes(string name)
        {
            using Stream stream = Assembly.GetExecutingAssembly().GetManifestResourceStream("NexusFramework.payloads." + name)
                ?? throw new FileNotFoundException("Embedded payload not found: " + name);
            using var ms = new MemoryStream();
            stream.CopyTo(ms);
            return ms.ToArray();
        }
    }

    internal static class Json
    {
        internal static JsonElement Get(JsonElement e, string key)
            => e.ValueKind == JsonValueKind.Object && e.TryGetProperty(key, out var v) ? v : default;

        internal static bool Has(JsonElement e, string key)
            => e.ValueKind == JsonValueKind.Object && e.TryGetProperty(key, out _);

        internal static string Str(JsonElement e, string key, string fallback = "")
        {
            var v = Get(e, key);
            return v.ValueKind switch
            {
                JsonValueKind.Undefined or JsonValueKind.Null => fallback,
                JsonValueKind.String => v.GetString() ?? fallback,
                _ => v.ToString()
            };
        }

        internal static string? OptionalStr(JsonElement e, string key)
        {
            var v = Get(e, key);
            return v.ValueKind == JsonValueKind.Undefined || v.ValueKind == JsonValueKind.Null ? null : Str(e, key);
        }

        private static string? NumberText(JsonElement e, string key)
        {
            var v = Get(e, key);
            return v.ValueKind == JsonValueKind.Undefined ? null : v.GetRawText().Trim('"');
        }

        internal static int Int(JsonElement e, string key)
            => int.TryParse(NumberText(e, key), NumberStyles.Any, CultureInfo.InvariantCulture, out int i) ? i : 0;

        internal static int? OptionalInt(JsonElement e, string key) => Has(e, key) ? Int(e, key) : (int?)null;

        internal static long Long(JsonElement e, string key)
            => long.TryParse(NumberText(e, key), NumberStyles.Integer, CultureInfo.InvariantCulture, out long l) ? l : 0;

        internal static long? OptionalLong(JsonElement e, string key) => Has(e, key) ? Long(e, key) : (long?)null;

        internal static float Float(JsonElement e, string key)
            => float.TryParse(NumberText(e, key), NumberStyles.Any, CultureInfo.InvariantCulture, out float f) ? f : 0f;

        internal static ulong ULong(JsonElement e, string key)
        {
            var v = Get(e, key);
            return v.ValueKind == JsonValueKind.Undefined ? 0 : ParseUnsigned(v);
        }

        internal static uint UInt(JsonElement e, string key) => (uint)ULong(e, key);

        internal static bool Bool(JsonElement e, string key)
        {
            var v = Get(e, key);
            return v.ValueKind == JsonValueKind.True ||
                   (v.ValueKind == JsonValueKind.Number && v.GetRawText() != "0") ||
                   (v.ValueKind == JsonValueKind.String && (v.GetString() == "true" || v.GetString() == "1"));
        }

        internal static ulong Hex(JsonElement e, string key)
        {
            var v = Get(e, key);
            return v.ValueKind == JsonValueKind.Undefined || v.ValueKind == JsonValueKind.Null ? 0 : ParseHex(v.ToString());
        }

        internal static ulong ParseHex(string? text)
            => TryParseHex(text, out ulong value) ? value : 0;

        internal static bool TryParseHex(string? text, out ulong value)
        {
            string t = (text ?? "").Trim();
            if (t.StartsWith("0x", StringComparison.OrdinalIgnoreCase))
                t = t.Substring(2);
            return ulong.TryParse(t, NumberStyles.HexNumber, CultureInfo.InvariantCulture, out value);
        }

        internal static ulong ParseUnsigned(JsonElement v)
        {
            string val = (v.ValueKind == JsonValueKind.String ? v.GetString() ?? "" : v.GetRawText()).Trim();

            if (val.StartsWith("0x", StringComparison.OrdinalIgnoreCase))
                return ulong.TryParse(val.Substring(2), NumberStyles.HexNumber, CultureInfo.InvariantCulture, out ulong h) ? h : 0;

            if (ulong.TryParse(val, NumberStyles.Integer, CultureInfo.InvariantCulture, out ulong d))
                return d;

            return long.TryParse(val, NumberStyles.Integer, CultureInfo.InvariantCulture, out long s) ? unchecked((ulong)s) : 0;
        }

        internal static List<T> List<T>(JsonElement e, string key, Func<JsonElement, T> parse)
        {
            var list = new List<T>();
            var array = Get(e, key);

            if (array.ValueKind == JsonValueKind.Array)
                foreach (var item in array.EnumerateArray())
                    list.Add(parse(item));

            return list;
        }

        internal static ulong[] ULongArray(JsonElement e, string key) => List(e, key, ParseUnsigned).ToArray();

        internal static string[] StrArray(JsonElement e, string key)
            => List(e, key, x => x.ValueKind == JsonValueKind.String ? x.GetString() ?? "" : "").ToArray();
    }
}
