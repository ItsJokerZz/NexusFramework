using System;
using System.Collections.Generic;
using System.Linq;
using System.Net;
using System.Net.NetworkInformation;
using System.Net.Sockets;
using System.Text;
using System.Threading;
using System.Threading.Tasks;
using static NexusFramework.Definitions;

namespace NexusFramework
{
    public partial class Library
    {
        private sealed class LocalInterface
        {
            public IPAddress Address = IPAddress.None;
            public IPAddress Mask = IPAddress.None;

            public IPAddress Broadcast
            {
                get
                {
                    byte[] a = Address.GetAddressBytes(), m = Mask.GetAddressBytes();
                    for (int i = 0; i < 4; i++)
                        a[i] = (byte)(a[i] | ~m[i]);
                    return new IPAddress(a);
                }
            }

            public int PrefixLength
            {
                get
                {
                    int bits = 0;
                    foreach (byte b in Mask.GetAddressBytes())
                        for (int v = b; v != 0; v >>= 1)
                            bits += v & 1;
                    return bits;
                }
            }
        }

        private static List<LocalInterface> LocalInterfaces()
        {
            var list = new List<LocalInterface>();

            foreach (var ni in NetworkInterface.GetAllNetworkInterfaces())
            {
                if (ni.OperationalStatus != OperationalStatus.Up)
                    continue;

                if (ni.NetworkInterfaceType != NetworkInterfaceType.Ethernet &&
                    ni.NetworkInterfaceType != NetworkInterfaceType.Wireless80211)
                    continue;

                foreach (var ua in ni.GetIPProperties().UnicastAddresses)
                {
                    if (ua.Address.AddressFamily != AddressFamily.InterNetwork || ua.IPv4Mask == null)
                        continue;

                    byte[] b = ua.Address.GetAddressBytes();
                    if (b[0] == 127 || (b[0] == 169 && b[1] == 254))
                        continue;

                    list.Add(new LocalInterface { Address = ua.Address, Mask = ua.IPv4Mask });
                }
            }

            return list;
        }

        private static DiscoveredConsole? ParseDiscoveryReply(string text, IPAddress from)
        {
            if (!text.StartsWith("HTTP/1.1 ", StringComparison.Ordinal))
                return null;

            var lines = text.Replace("\r", "").Split('\n');
            var fields = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);

            foreach (var line in lines.Skip(1))
            {
                int colon = line.IndexOf(':');
                if (colon > 0)
                    fields[line.Substring(0, colon).Trim()] = line.Substring(colon + 1).Trim();
            }

            fields.TryGetValue("host-type", out string? type);
            type = type?.ToUpperInvariant();

            if (type != "PS4" && type != "PS5")
                return null;

            if (!fields.TryGetValue("host-id", out string? id) || string.IsNullOrEmpty(id))
                return null;

            var status = lines[0].Split(' ');
            int.TryParse(status.Length > 1 ? status[1] : "", out int code);

            fields.TryGetValue("host-name", out string? name);
            fields.TryGetValue("system-version", out string? version);

            return new DiscoveredConsole
            {
                Type = type!,
                Id = id!,
                Name = string.IsNullOrWhiteSpace(name) ? "?" : name!,
                IP = from.ToString(),
                StatusCode = code,
                Standby = code == 620,
                SystemVersion = version ?? string.Empty,
            };
        }

        public static async Task<List<DiscoveredConsole>> DiscoverConsoles(int waitMs = 1500, bool checkNexus = true,
                                                                           bool ps4 = true, bool ps5 = true)
        {
            var types = new List<string>();
            if (ps4) types.Add("PS4");
            if (ps5) types.Add("PS5");

            var found = new Dictionary<string, DiscoveredConsole>();
            var tasks = new List<Task>();

            foreach (var itf in LocalInterfaces())
                foreach (var type in types)
                    tasks.Add(Task.Run(async () =>
                    {
                        int port = type == "PS4" ? 987 : 9302;
                        string version = type == "PS4" ? "00020020" : "00030010";

                        try
                        {
                            using var udp = new UdpClient(new IPEndPoint(itf.Address, 0)) { EnableBroadcast = true };
                            byte[] request = Encoding.ASCII.GetBytes(
                                $"SRCH * HTTP/1.1\ndevice-discovery-protocol-version:{version}\n");

                            for (int repeat = 0; repeat < 2; repeat++)
                                foreach (var target in new[] { itf.Broadcast, IPAddress.Broadcast })
                                    try { await udp.SendAsync(request, request.Length, new IPEndPoint(target, port)).ConfigureAwait(false); }
                                    catch { }

                            var deadline = DateTime.UtcNow.AddMilliseconds(waitMs);

                            while (true)
                            {
                                var left = deadline - DateTime.UtcNow;
                                if (left <= TimeSpan.Zero)
                                    break;

                                var receive = udp.ReceiveAsync();
                                if (await Task.WhenAny(receive, Task.Delay(left)).ConfigureAwait(false) != receive)
                                {
                                    Utilities.Observe(receive);
                                    break;
                                }

                                UdpReceiveResult reply;
                                try { reply = await receive.ConfigureAwait(false); }
                                catch (SocketException) { continue; }

                                var console = ParseDiscoveryReply(Encoding.UTF8.GetString(reply.Buffer), reply.RemoteEndPoint.Address);
                                if (console != null && console.Type == type)
                                    lock (found) found[console.Id] = console;
                            }
                        }
                        catch
                        {
                        }
                    }));

            await Task.WhenAll(tasks).ConfigureAwait(false);

            var list = found.Values.OrderBy(c => c.Type).ThenBy(c => c.IP, StringComparer.Ordinal).ToList();

            if (checkNexus)
                await Task.WhenAll(list.Where(c => !c.Standby).Select(c => InspectAsync(c, 800))).ConfigureAwait(false);

            return list;
        }

        public static async Task<DiscoveredConsole?> GetConsole(string address, int timeoutMs = 800)
        {
            var console = new DiscoveredConsole { IP = address };
            await InspectAsync(console, timeoutMs).ConfigureAwait(false);
            return console.NexusRunning ? console : null;
        }

        private static async Task InspectAsync(DiscoveredConsole console, int timeoutMs)
        {
            if (!await Utilities.IsPortOpenAsync(console.IP, Utilities.ApiPort, timeoutMs).ConfigureAwait(false))
                return;

            var version = await Utilities.ProbeAsync(console.IP, "version").ConfigureAwait(false);
            if (!Json.Has(version, "VERSION"))
                return;

            console.NexusRunning = true;
            console.StatusCode = 200;
            console.PayloadVersion = Json.Str(version, "VERSION");
            console.PayloadBuild = Json.Int(version, "NUMBER");

            var system = Utilities.ProbeAsync(console.IP, "get_sys_info");
            var app = Utilities.ProbeAsync(console.IP, "get_proc_info");
            await Task.WhenAll(system, app).ConfigureAwait(false);

            var info = system.Result;
            var temps = Json.Get(info, "TEMPS");
            console.Firmware = Json.Str(info, "FW");
            console.Model = Json.Str(info, "MODEL");
            console.ConsoleType = Json.Str(info, "TYPE");
            console.CpuTemp = Json.OptionalInt(temps, "CPU");
            console.SocTemp = Json.OptionalInt(temps, "SOC");
            console.RunningTitleId = Json.Str(app.Result, "TID");
            console.RunningApp = Json.Str(app.Result, "NAME");

            if (console.Name.Length == 0)
                console.Name = Json.Str(info, "NAME");
            if (console.Type.Length == 0)
                console.Type = console.Model.StartsWith("CFI", StringComparison.OrdinalIgnoreCase) ? "PS5" : "PS4";
        }

        public static async Task<List<string>> SweepForNexus(int timeoutMs = 400)
        {
            var targets = new List<string>();

            foreach (var itf in LocalInterfaces())
            {
                if (itf.PrefixLength < 22)
                    continue;

                uint ip = ToHostOrder(itf.Address), mask = ToHostOrder(itf.Mask);
                uint network = ip & mask, hosts = ~mask;

                for (uint h = 1; h < hosts; h++)
                    if (network + h != ip)
                        targets.Add(FromHostOrder(network + h).ToString());
            }

            var hits = new List<string>();
            using var gate = new SemaphoreSlim(128);

            await Task.WhenAll(targets.Select(async address =>
            {
                await gate.WaitAsync().ConfigureAwait(false);
                try
                {
                    if (await Utilities.IsPortOpenAsync(address, Utilities.ApiPort, timeoutMs).ConfigureAwait(false))
                        lock (hits) hits.Add(address);
                }
                finally
                {
                    gate.Release();
                }
            })).ConfigureAwait(false);

            hits.Sort(StringComparer.Ordinal);
            return hits;
        }

        private static uint ToHostOrder(IPAddress address)
        {
            byte[] b = address.GetAddressBytes();
            return (uint)(b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3]);
        }

        private static IPAddress FromHostOrder(uint value) =>
            new IPAddress(new[] { (byte)(value >> 24), (byte)(value >> 16), (byte)(value >> 8), (byte)value });
    }
}
