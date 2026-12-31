using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Net;
using System.Net.NetworkInformation;
using System.Net.Sockets;
using System.Text;
using NexusFramework;
using static NexusFramework.Definitions;

namespace libframe4
{
    public partial class FRAME4
    {
        private const string LIBRARY_VERSION = "0.3.2";

        public FRAME4(IPAddress addr) => address = addr.ToString();

        public FRAME4(string ip) : this(IPAddress.Parse(ip)) { }

        public void Connect() => Open();

        public void Disconnect() => Close(async () =>
        {
            if (scanPid != -1)
            {
                scanPid = -1;

                try
                {
                    await api.ClearScan().ConfigureAwait(false);
                }
                catch (NexusFrameworkException)
                {
                }
            }

            await api.Disconnect(clearTarget: false).ConfigureAwait(false);
        });

        public void UnloadPayload() => Close(() => api.Unload(clearTarget: false));

        public static string FindPlayStation()
            => Discover(4000) ?? throw new Exception("libframe4 broadcast error: no console answered");

        public string GetConsoleDebugVersion()
        {
            CheckConnected();
            return LIBRARY_VERSION;
        }

        public static string GetLocalIPAddress()
        {
            foreach (NetworkInterface adapter in NetworkInterface.GetAllNetworkInterfaces())
            {
                string description = adapter.Description.ToLowerInvariant();

                if (adapter.OperationalStatus != OperationalStatus.Up ||
                    (adapter.NetworkInterfaceType != NetworkInterfaceType.Ethernet &&
                     adapter.NetworkInterfaceType != NetworkInterfaceType.Wireless80211) ||
                    new[] { "vmware", "vethernet", "radmin" }.Any(description.Contains))
                    continue;

                foreach (UnicastIPAddressInformation unicast in adapter.GetIPProperties().UnicastAddresses)
                    if (unicast.Address.AddressFamily == AddressFamily.InterNetwork)
                        return unicast.Address.ToString();
            }

            throw new Exception("No network adapters with an IPv4 address in the system!");
        }

        public ConsoleInfo GetConsoleInformation()
        {
            TargetInfo target = ReadTargetInfo();
            int firmware = (int)Math.Round(target.Firmware * 100);
            int version = int.Parse(firmware.ToString("D4", CultureInfo.InvariantCulture), NumberStyles.HexNumber) << 16;

            return new ConsoleInfo
            {
                psid = PsidBytes(target.PSID),
                upd_version = version,
                sdk_version = version,
                kernelOsType = "FreeBSD",
                kernelOsRelease = string.Empty,
                kernelVersion = string.Empty,
                hardwareModel = target.Model,
                hardwareNumCpus = IsPs5(target.Model) ? 16 : 8,
            };
        }

        private static bool IsPs5(string model) => model.IndexOf("FI-", StringComparison.OrdinalIgnoreCase) >= 0;

        private static byte[] PsidBytes(string text)
        {
            string hex = new string(text.Where(Uri.IsHexDigit).ToArray());
            var psid = new byte[16];

            for (int i = 0; i < psid.Length && i * 2 + 2 <= hex.Length; i++)
                psid[i] = byte.Parse(hex.Substring(i * 2, 2), NumberStyles.HexNumber, CultureInfo.InvariantCulture);

            return psid;
        }

        public string GetPSID() => string.Concat(GetConsoleInformation().psid.Select(b => b.ToString("X2")));

        public void SetFanThresholdCelsius(byte temperature) => Send(() => api.SetFanThreshold(temperature));

        public void SetFanThresholdFahrenheit(byte temperature)
            => Send(() => api.SetFanThreshold((int)(5.0f / 9.0f * (temperature - 32))));

        private void Ext(Func<System.Threading.Tasks.Task> call) => Send(call);

        public KernelVmMap GetKernelVmMap() => new KernelVmMap(Send(() => api.GetKernelMaps()).Select(m => new KernelMemoryEntry
        {
            name = m.Name,
            start = m.Start,
            end = m.End,
            offset = m.PhysicalAddress,
            prot = (uint)m.Protection,
        }).ToArray());

        public ulong ReadMSR(uint reg) => Send(() => api.ReadMSR(reg));

        public byte[] ReadPhysicalMemory(ulong address, int length)
            => Send(() => api.ReadPhysicalMemory<byte[]>(address, (uint)length));

        public byte ReadByte(int pid, ulong address) => ReadMemory(pid, address, 1)[0];
        public char ReadChar(int pid, ulong address) => BitConverter.ToChar(ReadMemory(pid, address, 2), 0);
        public short ReadInt16(int pid, ulong address) => BitConverter.ToInt16(ReadMemory(pid, address, 2), 0);
        public ushort ReadUInt16(int pid, ulong address) => BitConverter.ToUInt16(ReadMemory(pid, address, 2), 0);
        public int ReadInt32(int pid, ulong address) => BitConverter.ToInt32(ReadMemory(pid, address, 4), 0);
        public uint ReadUInt32(int pid, ulong address) => BitConverter.ToUInt32(ReadMemory(pid, address, 4), 0);
        public long ReadInt64(int pid, ulong address) => BitConverter.ToInt64(ReadMemory(pid, address, 8), 0);
        public ulong ReadUInt64(int pid, ulong address) => BitConverter.ToUInt64(ReadMemory(pid, address, 8), 0);
        public float ReadSingle(int pid, ulong address) => BitConverter.ToSingle(ReadMemory(pid, address, 4), 0);
        public double ReadDouble(int pid, ulong address) => BitConverter.ToDouble(ReadMemory(pid, address, 8), 0);

        public void WriteSByte(int pid, ulong address, sbyte value) => WriteMemory(pid, address, new[] { unchecked((byte)value) });
        public void WriteByte(int pid, ulong address, byte value) => WriteMemory(pid, address, new[] { value });
        public void WriteChar(int pid, ulong address, char value) => WriteMemory(pid, address, BitConverter.GetBytes(value));
        public void WriteInt16(int pid, ulong address, short value) => WriteMemory(pid, address, BitConverter.GetBytes(value));
        public void WriteUInt16(int pid, ulong address, ushort value) => WriteMemory(pid, address, BitConverter.GetBytes(value));
        public void WriteInt32(int pid, ulong address, int value) => WriteMemory(pid, address, BitConverter.GetBytes(value));
        public void WriteUInt32(int pid, ulong address, uint value) => WriteMemory(pid, address, BitConverter.GetBytes(value));
        public void WriteInt64(int pid, ulong address, long value) => WriteMemory(pid, address, BitConverter.GetBytes(value));
        public void WriteUInt64(int pid, ulong address, ulong value) => WriteMemory(pid, address, BitConverter.GetBytes(value));
        public void WriteSingle(int pid, ulong address, float value) => WriteMemory(pid, address, BitConverter.GetBytes(value));
        public void WriteDouble(int pid, ulong address, double value) => WriteMemory(pid, address, BitConverter.GetBytes(value));

        public string ReadString(int pid, ulong address) => ReadText(pid, address);

        public string ReadString(int pid, ulong address, int lenght)
            => new string(ReadMemory(pid, address, lenght).TakeWhile(b => b != 0).Select(b => (char)b).ToArray());

        public void WriteString(int pid, ulong address, string str)
            => WriteMemory(pid, address, Encoding.ASCII.GetBytes(str + "\0"));

        public ulong LoadElf(int pid, byte[] elf) => StartElf(pid, elf);

        public ulong LoadElf(int pid, string filename) => LoadElf(pid, File.ReadAllBytes(filename));

        public int LoadPRX(string procName, string prxPath)
        {
            LoadedModule module = Send(() => api.LoadModule(prxPath, ProcessTarget.Exec(procName)));
            return module == null ? -1 : (int)module.Handle;
        }

        public void UnloadPRX(string procName, int prxHandle) => Send(async () =>
        {
            ProcessTarget process = ProcessTarget.Exec(procName);
            ModuleEntry module = (await api.GetModules(process).ConfigureAwait(false)).FirstOrDefault(m => m.Handle == prxHandle)
                                 ?? throw new NexusFrameworkException($"{procName} has no module with handle {prxHandle}.");

            await api.UnloadModule(module, process).ConfigureAwait(false);
        });

        public ModuleList GetModuleList(int pid)
        {
            List<ModuleEntry> modules = Send(() => api.GetModules(Target(pid)));
            MemoryEntry[] maps = GetProcessMaps(pid).entries;
            var starts = modules.Select(m => m.Base).OrderBy(b => b).ToArray();

            return new ModuleList(pid, modules.Select(m =>
            {
                ulong limit = starts.FirstOrDefault(b => b > m.Base);
                int first = Array.FindIndex(maps, e => m.Base >= e.start && m.Base < e.end);
                MemoryEntry[] own = first < 0
                    ? Array.Empty<MemoryEntry>()
                    : maps.Skip(first).TakeWhile(e => (limit == 0 || e.start < limit) && e.name == maps[first].name).ToArray();

                MemoryEntry[] text = Run(own, 0, IsCode);
                MemoryEntry[] data = Run(own, text.Length, e => !IsCode(e) && (e.prot & 2) != 0);

                return new ModuleListEntry
                {
                    handle = (uint)m.Handle,
                    name = m.Name,
                    text_address = m.Base,
                    text_size = Size(text),
                    data_address = data.Length > 0 ? data[0].start : 0,
                    data_size = Size(data),
                };
            }).ToArray());
        }

        private static bool IsCode(MemoryEntry entry) => (entry.prot & 4) != 0;

        private static MemoryEntry[] Run(MemoryEntry[] entries, int from, Func<MemoryEntry, bool> passes)
            => entries.Skip(from).SkipWhile(e => !passes(e)).TakeWhile(passes).ToArray();

        private static uint Size(MemoryEntry[] run) => run.Length == 0 ? 0 : (uint)(run[run.Length - 1].end - run[0].start);

        private int scanPid = -1;
        private bool scanEmpty;
        private List<MemoryEntry> scanSections;
        private List<ulong> scanResults;

        public void ScanProcess<T>(int pid, int firstScan, byte[] selectedSections, ScanCompareType compareType, T value, T? extraValue = null)
            where T : struct
        {
            CheckConnected();
            TypeOf(value);
            scanResults = null;

            if (firstScan == 1)
                StartSections(pid, selectedSections, value, FirstRequest(compareType, value, extraValue));
            else
                Narrow(pid, compareType, value, extraValue);
        }

        private void StartSections(int pid, byte[] selected, object value, ScanRequest request)
        {
            MemoryEntry[] maps = GetProcessMaps(pid).entries;
            var chosen = maps.Where((e, i) => selected != null && i < selected.Length && selected[i] != 0 && (e.prot & 1) != 0).ToList();

            scanPid = -1;
            if (chosen.Count == 0)
                throw new Exception("libframe4: no readable section selected");

            ulong start = chosen[0].start, end = chosen[chosen.Count - 1].end;
            bool gaps = maps.Count(e => (e.prot & 1) != 0 && e.start >= start && e.end <= end) != chosen.Count;

            scanSections = gaps ? chosen : null;
            scanEmpty = request.Nothing;

            if (!scanEmpty)
                StartScan(pid, value, request, new ScanRange { Start = start, End = end, Protection = MemoryProtection.Read });

            scanPid = pid;
        }

        private void Narrow(int pid, ScanCompareType compare, object value, object extra)
        {
            CheckScan(pid);

            if (scanEmpty || compare == ScanCompareType.UnknownInitialValue)
                return;

            ScanRequest request = PlainRequest(compare, value, extra);

            if (request == null)
            {
                request = new ScanRequest { Compare = SinceLastPass(compare) };
                if (compare == ScanCompareType.IncreasedValueBy || compare == ScanCompareType.DecreasedValueBy)
                    request.Value = Text(value);
            }

            if (request.Nothing)
                scanEmpty = true;
            else
                Send(() => api.NextScan(request.Compare, request.Value, request.Value2, request.Epsilon));
        }

        private static ScanCompare SinceLastPass(ScanCompareType compare)
        {
            switch (compare)
            {
                case ScanCompareType.IncreasedValue: return ScanCompare.Increased;
                case ScanCompareType.IncreasedValueBy: return ScanCompare.IncreasedBy;
                case ScanCompareType.DecreasedValue: return ScanCompare.Decreased;
                case ScanCompareType.DecreasedValueBy: return ScanCompare.DecreasedBy;
                case ScanCompareType.ChangedValue: return ScanCompare.Changed;
                case ScanCompareType.UnchangedValue: return ScanCompare.Unchanged;
                default: throw new ArgumentOutOfRangeException(nameof(compare), compare, null);
            }
        }

        private void CheckScan(int pid)
        {
            CheckConnected();
            if (scanPid != pid)
                throw StatusError(CMD_STATUS.CMD_SCAN_NOTSTARTED);
        }

        public ulong GetScanResultsCount(int pid)
        {
            CheckScan(pid);

            if (scanEmpty)
                return 0;

            ScanStatus status = Send(() => api.GetScanStatus());

            if (status.Truncated)
                return MaxScanResults + 1;

            if (scanSections == null || status.Count > MaxScanResults)
                return (ulong)status.Count;

            return (ulong)Results(status.Count).Count;
        }

        public ulong[] GetScanResults(int pid)
        {
            ulong count = GetScanResultsCount(pid);

            if (count > MaxScanResults)
                throw new Exception("too many scan results");

            return count == 0 ? new ulong[0] : Results((long)count).ToArray();
        }

        private List<ulong> Results(long count)
        {
            if (scanResults == null)
            {
                List<ulong> all = ReadScanResults(count);
                scanResults = scanSections == null ? all : all.Where(InSections).ToList();
            }

            return scanResults;
        }

        private bool InSections(ulong address)
        {
            int low = 0, high = scanSections.Count - 1;

            while (low <= high)
            {
                int middle = (low + high) / 2;
                MemoryEntry section = scanSections[middle];

                if (address < section.start)
                    high = middle - 1;
                else if (address >= section.end)
                    low = middle + 1;
                else
                    return true;
            }

            return false;
        }

        public ulong ScanAOB(int pid, ulong start, uint length, uint aob_length, byte[] aob, byte[] mask)
        {
            if (aob == null)
                throw new Exception("aob can not be null");
            if (aob.Length != aob_length)
                throw new Exception("aob.Length != aob_length");
            if (mask != null && mask.Length != aob.Length)
                throw new Exception("mask and aob size missmatch (mask.Length != aob.Length)");
            if (mask != null && mask.All(b => b == 0))
                throw new Exception("the mask specified does not mask any byte");

            AobScanResult result = Send(() => api.AobScan(Pattern(aob, mask),
                new ScanRange { Start = start, End = start + length }, 1, Target(pid)));

            return result.Addresses.Length > 0 ? result.Addresses[0] : 0;
        }
    }
}
