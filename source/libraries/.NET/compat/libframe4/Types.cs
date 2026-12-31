using System.Linq;
using System.Runtime.InteropServices;

namespace libframe4
{
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Ansi, Pack = 1)]
    public struct ConsoleInfo
    {
        [MarshalAs(UnmanagedType.ByValArray, SizeConst = 16)] public byte[] psid;
        public int upd_version;
        public int sdk_version;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 50)] public string kernelOsType;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 50)] public string kernelOsRelease;
        public int kernelOsRev;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 100)] public string kernelVersion;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 100)] public string hardwareModel;
        public int hardwareNumCpus;
    }

    public class ModuleListEntry
    {
        public uint handle;
        public string name;
        public ulong text_address;
        public uint text_size;
        public ulong data_address;
        public uint data_size;
    }

    public class ModuleList
    {
        public int pid;
        public ModuleListEntry[] entries;

        public ModuleList(int pid, ModuleListEntry[] entries)
        {
            this.pid = pid;
            this.entries = entries;
        }

        public ModuleListEntry FindEntry(string name, bool contains = false)
            => entries.FirstOrDefault(e => Names.Match(e.name, name, contains));
    }

    public class KernelMemoryEntry
    {
        public string name;
        public ulong start;
        public ulong end;
        public ulong offset;
        public uint prot;
    }

    public class KernelVmMap
    {
        public KernelMemoryEntry[] entries;

        public KernelVmMap(KernelMemoryEntry[] entries) => this.entries = entries;

        public KernelMemoryEntry FindEntry(string name, bool contains = false)
            => entries.FirstOrDefault(e => Names.Match(e.name, name, contains));

        public KernelMemoryEntry FindEntry(string name, int prot)
            => entries.FirstOrDefault(e => e.name == name && e.prot == prot);

        public KernelMemoryEntry FindEntry(ulong size)
            => entries.FirstOrDefault(e => e.end - e.start == size);
    }
}
