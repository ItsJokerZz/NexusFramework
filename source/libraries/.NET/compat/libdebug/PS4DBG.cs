using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Net;
using System.Runtime.InteropServices;
using NexusFramework;
using static NexusFramework.Definitions;

namespace libdebug
{
    public partial class PS4DBG
    {
        private const string LIBRARY_VERSION = "1.3";

        public string Version { get; private set; } = "";
        public int ExtFWVersion { get; private set; }

        public PS4DBG(IPAddress addr) => address = addr.ToString();

        public PS4DBG(string ip) : this(IPAddress.Parse(ip)) { }

        public bool Connect()
        {
            try
            {
                Open();
            }
            catch (Exception ex)
            {
                Console.WriteLine(ex);
            }

            return IsConnected;
        }

        public bool Disconnect()
        {
            try
            {
                Close(() => api.Disconnect(clearTarget: false));
                return true;
            }
            catch (Exception ex)
            {
                Console.WriteLine(ex);
                return false;
            }
        }

        public static string FindPlayStation(int timeout = 100, string subnet_mask = "255.255.255.0")
            => Discover(Math.Max(timeout, 1500)) ?? "";

        public string GetConsoleDebugVersion()
        {
            CheckConnected();
            return Version = LIBRARY_VERSION;
        }

        public int GetExtFWVersion()
        {
            if (ExtFWVersion == 0)
                Ext(() => { ExtFWVersion = (int)Math.Round(ReadTargetInfo().Firmware * 100); });

            return ExtFWVersion;
        }

        private static void Ext(Action call)
        {
            try
            {
                call();
            }
            catch (Exception ex)
            {
                Console.WriteLine(ex);
            }
        }

        private void Ext(Func<System.Threading.Tasks.Task> call) => Ext(() => { Send(call); });

        public void GetConsoleInformation() => ReadTargetInfo();

        public void LoadElf(int pid, byte[] elf) => StartElf(pid, elf);

        public void LoadElf(int pid, string filename) => LoadElf(pid, File.ReadAllBytes(filename));

        private List<ulong> EveryAddress(int pid, object value)
        {
            ulong step = value is byte[] bytes ? (ulong)bytes.Length
                       : value is string text ? (ulong)text.Length
                       : value is bool ? 1 : (ulong)Marshal.SizeOf(value);

            var sections = GetProcessMaps(pid).entries.Where(e => (e.prot & 1) != 0).ToArray();

            if (step == 0 || sections.Aggregate(0UL, (sum, e) => sum + (e.end - e.start) / step) > MaxScanResults)
                throw StatusError(CMD_STATUS.CMD_TOO_MUCH_DATA, new Exception($"over {MaxScanResults} addresses; scan for a value instead"));

            var addresses = new List<ulong>();
            foreach (MemoryEntry e in sections)
                for (ulong address = e.start; address + step <= e.end; address += step)
                    addresses.Add(address);

            return addresses;
        }

        public List<ulong> ScanProcess<T>(int pid, ScanCompareType compareType, T value, T extraValue = default)
        {
            CheckConnected();
            TypeOf(value);

            if (compareType == ScanCompareType.UnknownInitialValue)
                return EveryAddress(pid, value);

            ScanRequest request = FirstRequest(compareType, value, extraValue);
            if (request.Nothing)
                return new List<ulong>();

            try
            {
                ScanStatus status = StartScan(pid, value, request, new ScanRange { Protection = MemoryProtection.Read });

                if (status.Truncated)
                    throw StatusError(CMD_STATUS.CMD_TOO_MUCH_DATA, new Exception($"over {MaxScanResults} matches; scan for something rarer"));

                return ReadScanResults(status.Count);
            }
            finally
            {
                Ext(() => api.ClearScan());
            }
        }
    }
}
