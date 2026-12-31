using System;
using System.Collections.Generic;
using System.Linq;
using System.Text.Json;
using System.Threading.Tasks;

namespace NexusFramework
{
    public partial class Library
    {
        public async Task GetTargetInfo()
        {
            var json = await CallAsync("get_sys_info").ConfigureAwait(false);

            Target.Name = Json.Str(json, "NAME");
            Target.Model = Json.Str(json, "MODEL");
            Target.Username = Json.Str(json, "USER");
            Target.ConsoleType = Json.Str(json, "TYPE");
            Target.Firmware = Json.Float(json, "FW");
            Target.PSID = Json.Str(json, "PSID");
            Target.IDPS = Json.Str(json, "IDPS");
            Target.CPUFrequency = Json.Float(json, "CPU_FREQ");
            Target.Uptime = Json.Str(json, "UPTIME");

            var temps = Json.Get(json, "TEMPS");
            Target.CPUTemp = Json.Int(temps, "CPU");
            Target.SoCTemp = Json.Int(temps, "SOC");

            var disk = Json.Get(json, "DISK");
            Target.Storage.Total = Json.Str(disk, "TOTAL");
            Target.Storage.Free = Json.Str(disk, "FREE");
            Target.Storage.Used = Json.Str(disk, "USED");
            Target.Storage.PercentageUsed = Json.Str(disk, "%");

            await GetAPIVersioning().ConfigureAwait(false);
        }

        public async Task<List<Definitions.InstalledApp>> GetAppList(bool details = true)
        {
            var json = await CallAsync("get_app_list", Utilities.Query(("details", details))).ConfigureAwait(false);

            var apps = Json.List(json, "LIST", item => new Definitions.InstalledApp
            {
                TitleId = Json.Str(item, "TID"),
                Name = Json.Str(item, "NAME"),
                Version = Json.Str(item, "VERSION"),
                HasIcon = Json.Bool(item, "ICON"),
            });

            Target.AppList = apps.Select(a => a.TitleId).ToList();
            return apps;
        }

        public Task<byte[]> GetAppIcon(string? titleId = null)
            => CallBytesAsync("get_app_icon", Utilities.Query(("tid", titleId)));

        public async Task<NetworkInfo> GetNetworkInfo()
        {
            var json = await CallAsync("get_net_info").ConfigureAwait(false);

            return new NetworkInfo
            {
                Wireless = Json.Str(json, "DEVICE") == "wireless",
                Connected = Json.Get(json, "CONNECTED").ValueKind != JsonValueKind.False,
                IP = Json.Str(json, "IP"),
                Netmask = Json.Str(json, "NETMASK"),
                Gateway = Json.Str(json, "GATEWAY"),
                Dns = new[] { Json.Str(json, "DNS1"), Json.Str(json, "DNS2") }.Where(d => d.Length > 0).ToList(),
                MAC = Json.Str(json, "MAC"),
                HostName = Json.Str(json, "HOSTNAME"),
                Mtu = Json.Int(json, "MTU"),
                SSID = Json.Str(json, "SSID"),
                BSSID = Json.Str(json, "BSSID"),
                SignalPercent = Json.Int(json, "SIGNAL"),
                RssiDbm = Json.Int(json, "RSSI_DBM"),
                Channel = Json.Int(json, "CHANNEL"),
            };
        }

        public async Task<List<StorageMount>> GetStorage()
        {
            var json = await CallAsync("get_storage").ConfigureAwait(false);

            return Json.List(json, "LIST", m => new StorageMount
            {
                MountPoint = Json.Str(m, "MOUNT"),
                Device = Json.Str(m, "DEVICE"),
                Type = Json.Str(m, "TYPE"),
                Total = Json.ULong(m, "TOTAL"),
                Free = Json.ULong(m, "FREE"),
                ReadOnly = Json.Bool(m, "READ_ONLY"),
            });
        }

        public async Task<List<ConsoleUser>> GetUsers()
        {
            var json = await CallAsync("get_users").ConfigureAwait(false);

            return Json.List(json, "LIST", u => new ConsoleUser
            {
                Id = Json.Int(u, "ID"),
                Name = Json.Str(u, "NAME"),
                Foreground = Json.Bool(u, "FOREGROUND"),
            });
        }

        public async Task LogMessage(string? message = null)
        {
            await CallAsync("log_message", Utilities.Query(("msg", ExpandNewLines(message)))).ConfigureAwait(false);
        }

        public async Task SendNotification(string? message = null, string? subMessage = null,
            string? buttonText = null, string? deepLink = null, string? icon = null)
        {
            if (string.IsNullOrEmpty(buttonText) != string.IsNullOrEmpty(deepLink))
                throw new ArgumentException("A button needs both its text and a deep link.");

            await CallAsync("send_notify",
                Utilities.Query(("msg", ExpandNewLines(message)), ("sub", subMessage), ("action", buttonText),
                                ("uri", deepLink), ("icon", icon))).ConfigureAwait(false);
        }

        private static string? ExpandNewLines(string? text) => text?.Replace("\\n", Environment.NewLine);

        public async Task<FanThreshold> SetFanThreshold(int limit)
            => FanThreshold.From(await CallAsync("fan_threshold", Utilities.Query(("limit", limit))).ConfigureAwait(false));

        public async Task<FanThreshold> GetFanThreshold()
            => FanThreshold.From(await CallAsync("fan_threshold").ConfigureAwait(false));

        public async Task SetPowerState(Definitions.PowerStates value)
        {
            string action = value switch
            {
                Definitions.PowerStates.Off => "turnoff",
                Definitions.PowerStates.Standby => "standby",
                Definitions.PowerStates.Reboot => "reboot",
                _ => throw new ArgumentOutOfRangeException(nameof(value), value, null)
            };

            await CallAsync("system_state", Utilities.Query(("action", action))).ConfigureAwait(false);
        }

        public Task EjectDisc()
            => CallAsync("system_state", Utilities.Query(("action", "eject")));

        public async Task<int> GetRegistryInt(uint key)
            => (int)Json.Long(await CallAsync("registry", Utilities.Query(("key", Utilities.Hex(key)), ("type", "int"))).ConfigureAwait(false), "VALUE");

        public async Task<string> GetRegistryString(uint key)
            => Json.Str(await CallAsync("registry", Utilities.Query(("key", Utilities.Hex(key)), ("type", "string"))).ConfigureAwait(false), "VALUE");

        public Task SetRegistryInt(uint key, int value)
            => CallAsync("registry", Utilities.Query(("key", Utilities.Hex(key)), ("type", "int"), ("value", value)));

        public Task SetRegistryString(uint key, string value)
            => CallAsync("registry", Utilities.Query(("key", Utilities.Hex(key)), ("type", "string"), ("value", value)));

        public async Task AlarmBuzzer(Definitions.BuzzerModes mode)
        {
            await CallAsync("ring_buzzer", Utilities.Query(("type", (int)mode))).ConfigureAwait(false);
        }

        public Task SetFrontLight(Definitions.FrontLight state)
            => CallAsync("set_led", Utilities.Query(("state", state switch
            {
                Definitions.FrontLight.On => "on",
                Definitions.FrontLight.Standby => "standby",
                Definitions.FrontLight.StandbyBoot => "standby_boot",
                Definitions.FrontLight.StandbyShutdown => "standby_shutdown",
                Definitions.FrontLight.Shutdown => "shutdown",
                _ => throw new ArgumentOutOfRangeException(nameof(state), state, null)
            })));

        public async Task LaunchApplication(string titleId)
        {
            await CallAsync("launch_app", Utilities.Query(("tid", titleId))).ConfigureAwait(false);
        }

        public async Task ExitApplication()
        {
            await CallAsync("exit_app").ConfigureAwait(false);
        }

        public async Task LaunchURI(string URI)
        {
            await CallAsync("launch_uri", Utilities.Query(("uri", URI))).ConfigureAwait(false);
        }

        public async Task DumpKernel()
        {
            await CallAsync("dump_kernel").ConfigureAwait(false);
        }

        public async Task<int> ClearWebCache()
            => Json.Int(await CallAsync("clear_web_cache").ConfigureAwait(false), "COUNT");

        public async Task<Definitions.SystemStats> GetSystemStats()
        {
            var json = await CallAsync("get_sys_stats").ConfigureAwait(false);

            var cpu = Json.Get(json, "CPU");
            var ram = Json.Get(json, "RAM");
            var vram = Json.Get(json, "VRAM");
            var temps = Json.Get(json, "TEMPS");

            return new Definitions.SystemStats
            {
                CpuAverage = Json.Float(cpu, "AVERAGE"),
                CpuCores = Json.List(cpu, "CORES", c => c.ValueKind == JsonValueKind.Number ? c.GetSingle() : 0f).ToArray(),
                Threads = Json.Int(json, "THREADS"),
                RamUsedMB = Json.Int(ram, "USED"),
                RamTotalMB = Json.Int(ram, "TOTAL"),
                VramUsedMB = Json.Int(vram, "USED"),
                VramTotalMB = Json.Int(vram, "TOTAL"),
                CpuTemp = Json.Int(temps, "CPU"),
                SocTemp = Json.Int(temps, "SOC"),
            };
        }
    }

    public class NetworkInfo
    {
        public bool Wireless { get; internal set; }
        public bool Connected { get; internal set; }
        public string IP { get; internal set; } = string.Empty;
        public string Netmask { get; internal set; } = string.Empty;
        public string Gateway { get; internal set; } = string.Empty;
        public List<string> Dns { get; internal set; } = new();
        public string MAC { get; internal set; } = string.Empty;
        public string HostName { get; internal set; } = string.Empty;
        public int Mtu { get; internal set; }

        public string SSID { get; internal set; } = string.Empty;
        public string BSSID { get; internal set; } = string.Empty;
        public int SignalPercent { get; internal set; }
        public int RssiDbm { get; internal set; }
        public int Channel { get; internal set; }
    }

    public class StorageMount
    {
        public string MountPoint { get; internal set; } = string.Empty;
        public string Device { get; internal set; } = string.Empty;
        public string Type { get; internal set; } = string.Empty;
        public ulong Total { get; internal set; }
        public ulong Free { get; internal set; }
        public bool ReadOnly { get; internal set; }
        public override string ToString() => $"{MountPoint} ({Type})";
    }

    public class ConsoleUser
    {
        public int Id { get; internal set; }
        public string Name { get; internal set; } = string.Empty;

        public bool Foreground { get; internal set; }
        public override string ToString() => Name;
    }

    public sealed class FanThreshold
    {
        public int Current { get; set; }

        public int Default { get; set; }

        public int Min { get; set; }

        public int Max { get; set; }

        public bool Read { get; set; }

        internal static FanThreshold From(JsonElement response)
        {
            if (response.ValueKind != JsonValueKind.Object)
                throw new InvalidResponseException("'fan_threshold' returned no result.");

            return new FanThreshold
            {
                Current = Json.Int(response, "CURRENT"),
                Default = Json.Int(response, "DEFAULT"),
                Min = Json.Int(response, "MIN"),
                Max = Json.Int(response, "MAX"),
                Read = Json.Bool(response, "READ"),
            };
        }
    }
}
