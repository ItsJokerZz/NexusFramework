using System;
using System.Collections.Generic;

namespace NexusFramework
{
    public class Definitions
    {
        public class Versioning
        {
            public float Version { get; internal set; } = float.MinValue;
            public int BuildNumber { get; internal set; } = int.MinValue;
            public string BuildDate { get; internal set; } = string.Empty;
        }

        public static IReadOnlyList<string> ShellUI_TIDs
        { get; } = new[] { "NPXS40087", "NPXS20001" };

        public enum BuzzerModes
        {
            Continuous = -1, Stop,
            Single, Double, Triple
        }

        public enum FrontLight
        {
            On, Standby, StandbyBoot, StandbyShutdown, Shutdown
        }

        public enum PowerStates
        {
            Off, Standby, Reboot
        }

        [Flags]
        public enum MemoryProtection : uint
        {
            None = 0x00,
            Read = 0x01,
            Write = 0x02,
            Execute = 0x04,
            Copy = 0x08,

            ReadWrite = Read | Write,
            All = Read | Write | Execute,
            Default = All
        }

        public class TargetInfo
        {
            public class DiskInfo
            {
                public string Total { get; internal set; } = string.Empty;
                public string Free { get; internal set; } = string.Empty;
                public string Used { get; internal set; } = string.Empty;
                public string PercentageUsed { get; internal set; } = string.Empty;

                internal void Clear()
                {
                    Total = Free = Used = PercentageUsed = string.Empty;
                }
            }

            public DiskInfo Storage { get; } = new DiskInfo();

            public string IP { get; internal set; } = string.Empty;
            public string Name { get; internal set; } = string.Empty;
            public string ConsoleType { get; internal set; } = string.Empty;
            public float Firmware { get; internal set; } = float.MinValue;
            public string Model { get; internal set; } = string.Empty;
            public int CPUTemp { get; internal set; } = int.MinValue;
            public int SoCTemp { get; internal set; } = int.MinValue;
            public float CPUFrequency { get; internal set; } = float.MinValue;
            public string Username { get; internal set; } = string.Empty;
            public string PSID { get; internal set; } = string.Empty;
            public string IDPS { get; internal set; } = string.Empty;
            public bool Connected { get; internal set; } = false;
            public string Uptime { get; internal set; } = string.Empty;

            public List<string>? AppList { get; internal set; } = new List<string>();

            internal void Clear()
            {
                IP = string.Empty;
                Name = string.Empty;
                ConsoleType = string.Empty;
                Firmware = float.MinValue;
                Model = string.Empty;
                CPUTemp = int.MinValue;
                SoCTemp = int.MinValue;
                CPUFrequency = float.MinValue;
                Username = string.Empty;
                PSID = string.Empty;
                IDPS = string.Empty;
                Connected = false;
                Uptime = string.Empty;

                Storage.Clear();
                AppList?.Clear();
            }
        }

        public class ProcessList
        {
            public int AppId { get; internal set; } = int.MinValue;
            public int PID { get; internal set; } = int.MinValue;
            public string Exec { get; internal set; } = string.Empty;
            public string TitleId { get; internal set; } = string.Empty;
            public int ParentPID { get; internal set; }
            public int Threads { get; internal set; }
            public string State { get; internal set; } = string.Empty;
            public ulong VirtualSize { get; internal set; }
            public ulong ResidentPages { get; internal set; }
            public bool Debugged { get; internal set; }
        }

        public sealed class ProcessTarget
        {
            internal string Key { get; }
            internal string Value { get; }

            private ProcessTarget(string key, string value)
            {
                Key = key;
                Value = value;
            }

            public static ProcessTarget Pid(int pid) =>
                new ProcessTarget("pid", pid.ToString(System.Globalization.CultureInfo.InvariantCulture));

            public static ProcessTarget Exec(string name) => new ProcessTarget("exec", name);

            public static ProcessTarget TitleId(string titleId) => new ProcessTarget("tid", titleId);

            public static ProcessTarget AppId(int appId) =>
                new ProcessTarget("aid", appId.ToString(System.Globalization.CultureInfo.InvariantCulture));

            public static implicit operator ProcessTarget?(int? pid) => pid.HasValue ? Pid(pid.Value) : null;

            public override string ToString() => $"{Key}={Value}";
        }

        public class InstalledApp
        {
            public string TitleId { get; internal set; } = string.Empty;
            public string Name { get; internal set; } = string.Empty;
            public string Version { get; internal set; } = string.Empty;

            public bool HasIcon { get; internal set; }

            public override string ToString() => string.IsNullOrEmpty(Name) ? TitleId : $"{Name} ({TitleId})";
        }

        public class FileEntry
        {
            public string Name { get; internal set; } = string.Empty;

            public string Path { get; internal set; } = string.Empty;

            public bool IsDirectory { get; internal set; }
            public bool IsLink { get; internal set; }
            public ulong Size { get; internal set; }
            public DateTime Modified { get; internal set; }

            public uint Mode { get; internal set; }

            public override string ToString() => IsDirectory ? Name + "/" : Name;
        }

        public class FileCopy
        {
            public int Id { get; internal set; }
            public string Kind { get; internal set; } = string.Empty;
            public string From { get; internal set; } = string.Empty;
            public string To { get; internal set; } = string.Empty;

            public string State { get; internal set; } = string.Empty;
            public ulong Done { get; internal set; }
            public ulong Total { get; internal set; }
            public ulong Files { get; internal set; }
            public string? Error { get; internal set; }

            public bool Running => State == "copying" || State == "running";
            public ulong LinksSkipped { get; internal set; }
            public FileChecksums? Checksums { get; internal set; }
        }

        public class FileChecksums
        {
            public string Crc32 { get; internal set; } = string.Empty;
            public string Md5 { get; internal set; } = string.Empty;
            public string Sha256 { get; internal set; } = string.Empty;
        }

        public class AccessList
        {
            public bool Restricted { get; internal set; }
            public List<string> Addresses { get; internal set; } = new List<string>();
            public string You { get; internal set; } = string.Empty;
        }

        public class StartupCommand
        {
            public const string AnyGame = "*";

            public string Path { get; set; } = string.Empty;
            public Dictionary<string, string> Parameters { get; set; } = new Dictionary<string, string>();
            public string Title { get; set; } = string.Empty;
            public int WaitSeconds { get; set; }
        }

        public class PathSize
        {
            public ulong Size { get; internal set; }
            public ulong Files { get; internal set; }
            public ulong Folders { get; internal set; }

            public bool Complete { get; internal set; }
        }

        public class ProcessDump
        {
            public string Path { get; internal set; } = string.Empty;
            public string ReportPath { get; internal set; } = string.Empty;
            public ulong Size { get; internal set; }
            public bool Full { get; internal set; }
            public int Threads { get; internal set; }
        }

        public enum InstallState
        {
            Unknown,
            Installing,
            Paused,
            Done,
            Error,
            Cancelled,
        }

        public class PackageInstall
        {
            public int Id { get; internal set; }
            public string Name { get; internal set; } = string.Empty;
            public string Source { get; internal set; } = string.Empty;
            public string ContentId { get; internal set; } = string.Empty;
            public InstallState State { get; internal set; }
            public ulong Done { get; internal set; }
            public ulong Total { get; internal set; }
            public string? Error { get; internal set; }
        }

        public class DiscoveredConsole
        {
            public string Type { get; internal set; } = string.Empty;

            public string Id { get; internal set; } = string.Empty;
            public string Name { get; internal set; } = string.Empty;
            public string IP { get; internal set; } = string.Empty;

            public int StatusCode { get; internal set; }
            public bool Standby { get; internal set; }
            public string SystemVersion { get; internal set; } = string.Empty;

            public bool NexusRunning { get; internal set; }

            public string PayloadVersion { get; internal set; } = string.Empty;
            public int PayloadBuild { get; internal set; }
            public string Firmware { get; internal set; } = string.Empty;
            public string Model { get; internal set; } = string.Empty;
            public string ConsoleType { get; internal set; } = string.Empty;
            public string RunningTitleId { get; internal set; } = string.Empty;
            public string RunningApp { get; internal set; } = string.Empty;
            public int? CpuTemp { get; internal set; }
            public int? SocTemp { get; internal set; }

            public override string ToString() =>
                $"{Type} {Name} @ {IP}" + (Standby ? " (rest mode)" : "") + (NexusRunning ? " [Nexus]" : "");
        }

        public enum ApiErrorCode
        {
            Unknown = 0,
            NotConnected = 1,
            InvalidCommand = 2,
            InvalidArguments = 3,
            NoOpenApp = 4,
            PS4Only = 5,
            PS5Only = 6,
            TargetBusy = 7,
            NotAttached = 8,
            NotStopped = 9,
            NotFound = 10,
            LimitReached = 11,
            OperationFailed = 12,
        }

        public class ProcessDetails
        {
            public int PID { get; internal set; }
            public int ParentPID { get; internal set; }
            public string Name { get; internal set; } = string.Empty;
            public string TitleId { get; internal set; } = string.Empty;
            public int AppId { get; internal set; }
            public string State { get; internal set; } = string.Empty;
            public int Threads { get; internal set; }
            public int UserId { get; internal set; }
            public ulong Flags { get; internal set; }
            public int Nice { get; internal set; }
            public ulong VirtualSize { get; internal set; }
            public ulong ResidentPages { get; internal set; }
            public ulong RuntimeMicroseconds { get; internal set; }
            public DateTimeOffset StartTime { get; internal set; }
            public ulong AuthId { get; internal set; }
            public bool Debugged { get; internal set; }
            public int ModuleCount { get; internal set; }

            public ulong BaseAddress { get; internal set; }

            public string ExecutableName { get; internal set; } = string.Empty;

            public string ContentId { get; internal set; } = string.Empty;

            public string Path { get; internal set; } = string.Empty;
            public int MapCount { get; internal set; }
            public ulong MappedBytes { get; internal set; }
        }

        public class ThreadInfo
        {
            public int Id { get; internal set; }
            public string Name { get; internal set; } = string.Empty;
            public string State { get; internal set; } = string.Empty;
            public int Priority { get; internal set; }
            public int PriorityClass { get; internal set; }
            public int Nice { get; internal set; }
            public int LastCpu { get; internal set; }
            public ulong RuntimeMicroseconds { get; internal set; }
            public ulong UserMicroseconds { get; internal set; }
            public ulong SystemMicroseconds { get; internal set; }

            public string WaitChannel { get; internal set; } = string.Empty;

            public bool Detailed { get; internal set; }
        }

        public class KernelLayout
        {
            public ulong Text { get; internal set; }
            public ulong Data { get; internal set; }
            public ulong DataEnd { get; internal set; }
            public ulong Dmap { get; internal set; }

            public bool KernelPatches { get; internal set; }
            public bool CodePagesOpen { get; internal set; }
            public bool CodeOpen { get; internal set; }
        }

        public class KernelSearch
        {
            public List<ulong> Results { get; internal set; } = new List<ulong>();
            public ulong Scanned { get; internal set; }
            public ulong Skipped { get; internal set; }
            public bool Truncated { get; internal set; }
        }

        public class KernelMapping
        {
            public string Name { get; internal set; } = string.Empty;
            public ulong Start { get; internal set; }
            public ulong End { get; internal set; }
            public ulong PhysicalAddress { get; internal set; }
            public MemoryProtection Protection { get; internal set; }
        }

        public class Ps4DebugServer
        {
            public bool Enabled { get; internal set; }
            public int Port { get; internal set; }
            public bool Listening { get; internal set; }
            public int Frame4Port { get; internal set; }
            public bool Frame4Listening { get; internal set; }
            public int Clients { get; internal set; }
        }

        public class MemoryWrite
        {
            public ulong Address { get; }
            public byte[] Data { get; }

            public MemoryWrite(ulong address, byte[] data)
            {
                Address = address;
                Data = data ?? throw new ArgumentNullException(nameof(data));
            }
        }

        public class MemoryRange
        {
            public ulong Address { get; }
            public uint Length { get; }

            public MemoryRange(ulong address, uint length)
            {
                Address = address;
                Length = length;
            }
        }

        public class ModuleEntry
        {
            public int Handle { get; internal set; }
            public string Name { get; internal set; } = string.Empty;
            public ulong Base { get; internal set; }
            public ulong Entry { get; internal set; }

            public bool LoadedByNexus { get; internal set; }

            public string Path { get; internal set; } = string.Empty;
        }

        public class SystemStats
        {
            public float CpuAverage { get; internal set; }
            public float[] CpuCores { get; internal set; } = new float[0];
            public int Threads { get; internal set; }
            public int RamUsedMB { get; internal set; }
            public int RamTotalMB { get; internal set; }
            public int VramUsedMB { get; internal set; }
            public int VramTotalMB { get; internal set; }
            public int CpuTemp { get; internal set; }
            public int SocTemp { get; internal set; }
        }

        public enum ScanValueType
        {
            U8, U16, U32, U64,
            I8, I16, I32, I64,
            F32, F64,
            Bytes, String
        }

        public enum ScanCompare
        {
            Exact, NotEqual, Bigger, Smaller, Between,
            Increased, Decreased, Changed, Unchanged,
            IncreasedBy, DecreasedBy,

            Unknown
        }

        public class ScanRange
        {
            public ulong? Start { get; set; }
            public ulong? End { get; set; }

            public string? Module { get; set; }

            public MemoryProtection? Protection { get; set; }

            public int? Alignment { get; set; }
        }

        public class AobScanResult
        {
            public ulong[] Addresses { get; internal set; } = new ulong[0];
            public int Regions { get; internal set; }
            public ulong BytesScanned { get; internal set; }
            public ulong BytesUnreadable { get; internal set; }
            public bool Truncated { get; internal set; }
            public long TimeMs { get; internal set; }
        }

        public class ScanStatus
        {
            public bool Cancelled { get; internal set; }

            public bool Active { get; internal set; }

            public bool Busy { get; internal set; }
            public int PID { get; internal set; }
            public string Type { get; internal set; } = string.Empty;
            public long Count { get; internal set; }
            public int Passes { get; internal set; }
            public bool Truncated { get; internal set; }
            public long TimeMs { get; internal set; }

            public ulong BytesScanned { get; internal set; }

            public ulong BytesUnreadable { get; internal set; }
        }

        public class ScanResult
        {
            public ulong Address { get; internal set; }

            public string Value { get; internal set; } = string.Empty;

            public string? PreviousValue { get; internal set; }
        }

        public enum BreakpointMode
        {
            Break,

            Trace,

            Once
        }

        public enum WatchpointType
        {
            Execute,
            Write,
            ReadWrite
        }

        public enum WatchpointMethod
        {
            Auto,
            Hardware,
            Page
        }

        public enum DebugState
        {
            Detached,
            Running,
            Stopped
        }

        public enum DebugEventType
        {
            Unknown,
            Attached,
            Detached,
            Exited,
            Breakpoint,
            Trace,
            Watchpoint,
            WatchTrace,
            Exception,
            Signal,
            Stopped,
            Step
        }

        public class Registers
        {
            public ulong RAX { get; set; }
            public ulong RBX { get; set; }
            public ulong RCX { get; set; }
            public ulong RDX { get; set; }
            public ulong RSI { get; set; }
            public ulong RDI { get; set; }
            public ulong RBP { get; set; }
            public ulong RSP { get; set; }
            public ulong R8 { get; set; }
            public ulong R9 { get; set; }
            public ulong R10 { get; set; }
            public ulong R11 { get; set; }
            public ulong R12 { get; set; }
            public ulong R13 { get; set; }
            public ulong R14 { get; set; }
            public ulong R15 { get; set; }
            public ulong RIP { get; set; }
            public ulong RFLAGS { get; set; }
            public ulong CS { get; set; }
            public ulong SS { get; set; }
            public ulong FS { get; internal set; }
            public ulong GS { get; internal set; }
            public ulong ES { get; internal set; }
            public ulong DS { get; internal set; }
            public ulong TrapNo { get; internal set; }
            public ulong Err { get; internal set; }

            public Dictionary<string, ulong> ToDictionary() => new Dictionary<string, ulong>
            {
                ["RAX"] = RAX, ["RBX"] = RBX, ["RCX"] = RCX, ["RDX"] = RDX,
                ["RSI"] = RSI, ["RDI"] = RDI, ["RBP"] = RBP, ["RSP"] = RSP,
                ["R8"] = R8, ["R9"] = R9, ["R10"] = R10, ["R11"] = R11,
                ["R12"] = R12, ["R13"] = R13, ["R14"] = R14, ["R15"] = R15,
                ["RIP"] = RIP, ["RFLAGS"] = RFLAGS, ["CS"] = CS, ["SS"] = SS,
            };

            public override string ToString() =>
                $"RIP={RIP:X} RSP={RSP:X} RBP={RBP:X} RAX={RAX:X} RBX={RBX:X} RCX={RCX:X} RDX={RDX:X} RSI={RSI:X} RDI={RDI:X}";
        }

        public class FloatRegisters
        {
            public int ThreadId { get; internal set; }
            public ushort FCW { get; internal set; }
            public ushort FSW { get; internal set; }

            public byte FTW { get; internal set; }
            public uint MXCSR { get; internal set; }

            public string[] ST { get; internal set; } = new string[0];

            public string[] XMM { get; internal set; } = new string[0];

            public string[] YMMHigh { get; internal set; } = new string[0];

            public float XmmAsFloat(int index) => BitConverter.ToSingle(XmmBytes(index), 0);

            public double XmmAsDouble(int index) => BitConverter.ToDouble(XmmBytes(index), 0);

            public byte[] XmmBytes(int index)
            {
                string hex = XMM[index].StartsWith("0x", StringComparison.OrdinalIgnoreCase) ? XMM[index].Substring(2) : XMM[index];
                byte[] bytes = new byte[16];

                for (int i = 0; i < 16 && (i * 2 + 2) <= hex.Length; i++)
                    bytes[15 - i] = Convert.ToByte(hex.Substring(i * 2, 2), 16);

                return bytes;
            }
        }

        public class DebugRegisters
        {
            public int ThreadId { get; internal set; }
            public ulong DR0 { get; internal set; }
            public ulong DR1 { get; internal set; }
            public ulong DR2 { get; internal set; }
            public ulong DR3 { get; internal set; }
            public ulong DR6 { get; internal set; }
            public ulong DR7 { get; internal set; }
        }

        public class SegmentBases
        {
            public int ThreadId { get; internal set; }
            public ulong FS { get; internal set; }
            public ulong GS { get; internal set; }
        }

        public class CallFrame
        {
            public ulong PC { get; internal set; }
            public ulong SP { get; internal set; }
            public ulong FP { get; internal set; }
            public byte[] Locals { get; internal set; } = new byte[0];
            public ulong CodeAddress { get; internal set; }
            public byte[] Code { get; internal set; } = new byte[0];
        }

        public class AssembledCode
        {
            public ulong Address { get; internal set; }
            public byte[] Bytes { get; internal set; } = new byte[0];
            public int Instructions { get; internal set; }
        }

        public class DebuggerStatus
        {
            public bool Attached { get; internal set; }
            public int PID { get; internal set; }
            public DebugState State { get; internal set; }

            public int ThreadId { get; internal set; }
            public ulong PC { get; internal set; }

            public int Signal { get; internal set; }
            public int Breakpoints { get; internal set; }
            public int Watchpoints { get; internal set; }

            public ulong LastEvent { get; internal set; }

            public bool CrashDumps { get; internal set; }

            public Registers? Registers { get; internal set; }
        }

        public class Breakpoint
        {
            public int Id { get; internal set; }
            public ulong Address { get; internal set; }
            public bool Enabled { get; internal set; }

            public bool Armed { get; internal set; }

            public byte Original { get; internal set; }
            public BreakpointMode Mode { get; internal set; }
            public ulong Hits { get; internal set; }

            public string Condition { get; internal set; } = string.Empty;
            public int ThreadId { get; internal set; }
            public ulong Skip { get; internal set; }
        }

        public class Watchpoint
        {
            public int Index { get; internal set; }
            public bool Used { get; internal set; }
            public ulong Address { get; internal set; }
            public int Length { get; internal set; }
            public WatchpointType Type { get; internal set; }
            public BreakpointMode Mode { get; internal set; }
            public WatchpointMethod Method { get; internal set; }
            public ulong Hits { get; internal set; }
        }

        public class DebugThread
        {
            public int Id { get; internal set; }
            public string Name { get; internal set; } = string.Empty;
            public bool Suspended { get; internal set; }

            public bool IsStopThread { get; internal set; }
            public ulong PC { get; internal set; }
            public ulong SP { get; internal set; }
            public int Priority { get; internal set; }
            public string WaitChannel { get; internal set; } = string.Empty;
        }

        public class DebugEvent : EventArgs
        {
            public ulong Id { get; internal set; }
            public DebugEventType Type { get; internal set; }

            public string RawType { get; internal set; } = string.Empty;
            public int PID { get; internal set; }
            public int ThreadId { get; internal set; }
            public string ThreadName { get; internal set; } = string.Empty;

            public ulong PC { get; internal set; }

            public ulong Address { get; internal set; }
            public int BreakpointId { get; internal set; }

            public int WatchpointIndex { get; internal set; } = -1;
            public ulong Hits { get; internal set; }
            public int Signal { get; internal set; }

            public ulong FaultAddress { get; internal set; }
            public string Reason { get; internal set; } = string.Empty;

            public string DumpPath { get; internal set; } = string.Empty;
            public Registers? Registers { get; internal set; }

            public ulong Time { get; internal set; }

            public override string ToString() =>
                $"#{Id} {Type} pid={PID} thread={ThreadId} ({ThreadName}) pc=0x{PC:X}" +
                (Address != 0 ? $" addr=0x{Address:X}" : "") +
                (Signal != 0 ? $" sig={Signal}" : "");
        }

        public class MemoryEntry
        {
            public string Name { get; internal set; } = string.Empty;
            public ulong Start { get; internal set; } = ulong.MinValue;
            public ulong End { get; internal set; } = ulong.MinValue;
            public ulong Offset { get; internal set; } = ulong.MinValue;
            public uint Protection { get; internal set; } = uint.MinValue;
        }

        public class ProcessInfo
        {
            public MemoryEntry[] MemoryMaps { get; internal set; } = new MemoryEntry[0];

            public int AppID { get; internal set; } = int.MinValue;
            public int PID { get; internal set; } = int.MinValue;
            public string TitleID { get; internal set; } = string.Empty;
            public string Name { get; internal set; } = string.Empty;
            public string Region { get; internal set; } = string.Empty;
            public string Executable { get; internal set; } = string.Empty;
            public float Version { get; internal set; } = float.MinValue;
            public float SDKMinimum { get; internal set; } = float.MinValue;
            public string AppType { get; internal set; } = string.Empty;

            public ulong BaseAddress { get; internal set; }

            public int ModuleCount { get; internal set; }

            internal void Clear()
            {
                BaseAddress = 0;
                ModuleCount = 0;
                MemoryMaps = new MemoryEntry[0];
                AppID = int.MinValue;
                PID = int.MinValue;
                TitleID = string.Empty;
                Name = string.Empty;
                Region = string.Empty;
                Executable = string.Empty;
                Version = float.MinValue;
                SDKMinimum = float.MinValue;
                AppType = string.Empty;
            }
        }

        public class LoadedELF
        {
            public ulong Base { get; internal set; } = ulong.MinValue;
            public ulong Entry { get; internal set; } = ulong.MinValue;
            public int Size { get; internal set; } = int.MinValue;
            public bool Started { get; internal set; }
        }

        public class LoadedModule
        {
            public ulong Handle { get; internal set; } = ulong.MinValue;
            public string Module { get; internal set; } = string.Empty;

            public string Name { get; internal set; } = string.Empty;

            public ulong Base { get; internal set; }

            public bool AlreadyLoaded { get; internal set; }

            public bool LoadedByNexus { get; internal set; }

            public int? StartResult { get; internal set; }

            public int? PluginLoadResult { get; internal set; }
        }

        public class UnloadedModule
        {
            public ulong Handle { get; internal set; }
            public string Module { get; internal set; } = string.Empty;

            public int? StopResult { get; internal set; }

            public int? PluginUnloadResult { get; internal set; }
        }

        public class ModuleBase
        {
            public int Pid { get; internal set; }
            public string Module { get; internal set; } = string.Empty;
            public uint Handle { get; internal set; }
            public ulong Base { get; internal set; }

            public ulong End { get; internal set; }
            public ulong Size { get; internal set; }
            public ulong Entry { get; internal set; }
            public override string ToString() => $"{Module} at 0x{Base:X}";
        }

        public class CrossReference
        {
            public ulong Address { get; internal set; }

            public string Kind { get; internal set; } = string.Empty;

            public byte[] Bytes { get; internal set; } = Array.Empty<byte>();
            public override string ToString() => $"0x{Address:X} {Kind}";
        }

        public class LoadedShellcode
        {
            public ulong Entry { get; internal set; } = ulong.MinValue;
            public int Size { get; internal set; } = int.MinValue;
        }

        public class InstalledHooks
        {
            public ulong Base { get; internal set; }
            public string Name { get; internal set; } = string.Empty;
            public ulong Size { get; internal set; }
            public ulong Entry { get; internal set; }

            public long StartResult { get; internal set; }

            public Dictionary<string, ulong> Imports { get; internal set; } = new Dictionary<string, ulong>();

            public List<InstalledHook> Hooks { get; internal set; } = new List<InstalledHook>();
        }

        public class InstalledHook
        {
            public string Name { get; internal set; } = string.Empty;
            public ulong Original { get; internal set; }
            public ulong Hook { get; internal set; }

            public ulong Trampoline { get; internal set; }

            public string? Error { get; internal set; }
            public bool Placed => Trampoline != 0;
        }

        public class UninstalledHooks
        {
            public ulong Base { get; internal set; }
            public string Name { get; internal set; } = string.Empty;

            public long? StopResult { get; internal set; }

            public List<RemovedHook> Hooks { get; internal set; } = new List<RemovedHook>();

            public bool Freed { get; internal set; }

            public string? Note { get; internal set; }
        }

        public class RemovedHook
        {
            public string Name { get; internal set; } = string.Empty;
            public ulong Address { get; internal set; }
            public bool Restored { get; internal set; }
            public string? Error { get; internal set; }
        }

        public class RemovedDetour
        {
            public ulong Address { get; internal set; }

            public bool Freed { get; internal set; }

            public string? Note { get; internal set; }
        }

        public class HookList
        {
            public List<HookBlobInfo> Blobs { get; internal set; } = new List<HookBlobInfo>();

            public List<DetourInfo> Detours { get; internal set; } = new List<DetourInfo>();
        }

        public class HookBlobInfo
        {
            public int Pid { get; internal set; }
            public ulong Base { get; internal set; }
            public ulong Size { get; internal set; }
            public string Name { get; internal set; } = string.Empty;

            public bool HasStop { get; internal set; }

            public List<InstalledHook> Hooks { get; internal set; } = new List<InstalledHook>();
        }

        public class DetourInfo
        {
            public int Pid { get; internal set; }
            public ulong Address { get; internal set; }
            public ulong Destination { get; internal set; }
            public ulong Trampoline { get; internal set; }

            public int Size { get; internal set; }
        }

        [AttributeUsage(AttributeTargets.Field)]
        public class HookAttribute(string exportName) : Attribute
        {
            public string ExportName { get; } = exportName;
        }
    }
}
