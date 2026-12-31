using System;
using System.Linq;
using System.Runtime.InteropServices;

#if LIBFRAME4
namespace libframe4
#else
namespace libdebug
#endif
{
    public class Process
    {
        public string name;
        public int pid;

        public Process(string name, int pid)
        {
            this.name = name;
            this.pid = pid;
        }

        public override string ToString() => $"[{pid}] {name}";
    }

    public class ProcessList
    {
        public Process[] processes;

        public ProcessList(int number, string[] names, int[] pids)
        {
            processes = new Process[number];
            for (int i = 0; i < number; i++)
                processes[i] = new Process(names[i], pids[i]);
        }

        public Process FindProcess(string name, bool contains = false)
            => processes.FirstOrDefault(p => Names.Match(p.name, name, contains));
    }

    public class MemoryEntry
    {
        public string name;
        public ulong start;
        public ulong end;
        public ulong offset;
        public uint prot;
    }

    public class ProcessMap
    {
        public int pid;
        public MemoryEntry[] entries;

        public ProcessMap(int pid, MemoryEntry[] entries)
        {
            this.pid = pid;
            this.entries = entries;
        }

        public MemoryEntry FindEntry(string name, bool contains = false)
            => entries.FirstOrDefault(e => Names.Match(e.name, name, contains));

#if LIBFRAME4
        public MemoryEntry FindEntry(string name, int prot)
            => entries.FirstOrDefault(e => e.name == name && e.prot == prot);
#endif

        public MemoryEntry FindEntry(ulong size)
            => entries.FirstOrDefault(e => e.end - e.start == size);
    }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Ansi, Pack = 1)]
    public struct ProcessInfo
    {
        public int pid;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 40)] public string name;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 64)] public string path;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 16)] public string titleid;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 64)] public string contentid;
    }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Ansi, Pack = 1)]
    public struct ThreadInfo
    {
        public int pid;
        public int priority;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string name;
    }

    [StructLayout(LayoutKind.Sequential, Pack = 1)]
    public struct regs
    {
        public ulong r_r15, r_r14, r_r13, r_r12, r_r11, r_r10, r_r9, r_r8;
        public ulong r_rdi, r_rsi, r_rbp, r_rbx, r_rdx, r_rcx, r_rax;
        public uint r_trapno;
        public ushort r_fs, r_gs;
        public uint r_err;
        public ushort r_es, r_ds;
        public ulong r_rip, r_cs, r_rflags, r_rsp, r_ss;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct envxmm
    {
        public ushort en_cw;
        public ushort en_sw;
        public byte en_tw;
        public byte en_zero;
        public ushort en_opcode;
        public ulong en_rip;
        public ulong en_rdp;
        public uint en_mxcsr;
        public uint en_mxcsr_mask;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct acc
    {
        [MarshalAs(UnmanagedType.ByValArray, SizeConst = 10)] public byte[] fp_bytes;
        [MarshalAs(UnmanagedType.ByValArray, SizeConst = 6)] private byte[] fp_pad;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct xmmacc
    {
        [MarshalAs(UnmanagedType.ByValArray, SizeConst = 16)] public byte[] xmm_bytes;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct ymmacc
    {
        [MarshalAs(UnmanagedType.ByValArray, SizeConst = 16)] public byte[] ymm_bytes;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct xstate_hdr
    {
        public ulong xstate_bv;
        [MarshalAs(UnmanagedType.ByValArray, SizeConst = 16)] private byte[] xstate_rsrv0;
        [MarshalAs(UnmanagedType.ByValArray, SizeConst = 40)] private byte[] xstate_rsrv;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct savefpu_xstate
    {
        public xstate_hdr sx_hd;
        [MarshalAs(UnmanagedType.ByValArray, SizeConst = 16)] public ymmacc[] sx_ymm;
    }

    [StructLayout(LayoutKind.Sequential, Pack = 64)]
    public struct fpregs
    {
        public envxmm svn_env;
        [MarshalAs(UnmanagedType.ByValArray, SizeConst = 8)] public acc[] sv_fp;
        [MarshalAs(UnmanagedType.ByValArray, SizeConst = 16)] public xmmacc[] sv_xmm;
        [MarshalAs(UnmanagedType.ByValArray, SizeConst = 96)] private byte[] sv_pad;
        public savefpu_xstate sv_xstate;
    }

    [StructLayout(LayoutKind.Sequential, Pack = 1)]
    public struct dbregs
    {
        public ulong dr0, dr1, dr2, dr3, dr4, dr5, dr6, dr7;
        public ulong dr8, dr9, dr10, dr11, dr12, dr13, dr14, dr15;
    }

    internal static class Names
    {
        internal static bool Match(string name, string wanted, bool contains)
            => contains ? name.Contains(wanted) : name == wanted;
    }
}
