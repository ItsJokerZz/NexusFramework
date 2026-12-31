using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using System.Runtime.InteropServices;
using System.Threading;
using System.Threading.Tasks;
using NexusFramework;
using static NexusFramework.Definitions;

#if LIBFRAME4
namespace libframe4
{
    public partial class FRAME4
#else
namespace libdebug
{
    public partial class PS4DBG
#endif
    {
        private const int SIGTRAP = 5;

        private readonly Dictionary<int, Breakpoint> breakpoints = new Dictionary<int, Breakpoint>();

        private BlockingCollection<DebugEvent> events;
        private Thread eventThread;
        private int debuggedPid;

        public bool IsDebugging { get; private set; }

        [StructLayout(LayoutKind.Sequential, Pack = 1)]
        public struct DebuggerInterruptPacket
        {
            public uint lwpid;
            public uint status;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 40)] public string tdname;
            public regs reg64;
            public fpregs savefpu;
            public dbregs dbreg64;
        }

        public delegate void DebuggerInterruptCallback(uint lwpid, uint status, string tdname, regs regs, fpregs fpregs, dbregs dbregs);

        private void CheckDebugging()
        {
            if (!IsDebugging)
                throw new Exception($"{Prefix}: not debugging");
        }

        private T SendDebug<T>(Func<Task<T>> call)
        {
            CheckConnected();
            CheckDebugging();
            return Send(call);
        }

        private void SendDebug(Func<Task> call)
        {
            CheckConnected();
            CheckDebugging();
            Send(call);
        }

        public void AttachDebugger(int pid, DebuggerInterruptCallback callback)
        {
            CheckConnected();

            if (IsDebugging)
                throw new Exception($"{Prefix}: debugger already running?");

            var queue = new BlockingCollection<DebugEvent>();
            events = queue;
            debuggedPid = pid;
            breakpoints.Clear();
            api.DebugEventReceived += QueueEvent;

            try
            {
                Send(() => api.AttachDebugger(Target(pid), stop: false, listen: true));
            }
            catch
            {
                api.DebugEventReceived -= QueueEvent;
                queue.CompleteAdding();
                throw;
            }

            IsDebugging = true;

            eventThread = new Thread(() => ReportEvents(queue, callback)) { IsBackground = true, Name = Prefix + " debugger" };
            eventThread.Start();

            AppDomain.CurrentDomain.ProcessExit += DetachOnExit;
        }

        public void DetachDebugger()
        {
            CheckConnected();

            if (!IsDebugging)
                return;

            StopReporting();
            Send(() => api.DetachDebugger());
        }

        private void EndDebugging()
        {
            if (!IsDebugging)
                return;

            try
            {
                DetachDebugger();
            }
            catch (Exception ex)
            {
                System.Diagnostics.Trace.WriteLine($"{Prefix}: detaching failed: {ex.Message}");
            }
        }

        private void DetachOnExit(object sender, EventArgs e)
        {
            Task.Run(() => api.DetachDebugger()).ContinueWith(t => _ = t.Exception).Wait(3000);
        }

        private void StopReporting()
        {
            IsDebugging = false;
            AppDomain.CurrentDomain.ProcessExit -= DetachOnExit;
            api.DebugEventReceived -= QueueEvent;
            events.CompleteAdding();

            if (Thread.CurrentThread != eventThread)
                eventThread.Join(1000);
        }

        private void QueueEvent(object sender, DebugEvent e)
        {
            switch (e.Type)
            {
                case DebugEventType.Breakpoint:
                case DebugEventType.Watchpoint:
                case DebugEventType.Exception:
                case DebugEventType.Signal:
                case DebugEventType.Step:
                    if (e.PID != debuggedPid)
                        return;

                    try
                    {
                        events.Add(e);
                    }
                    catch (InvalidOperationException)
                    {
                    }

                    break;
            }
        }

        private void ReportEvents(BlockingCollection<DebugEvent> queue, DebuggerInterruptCallback callback)
        {
            foreach (DebugEvent e in queue.GetConsumingEnumerable())
            {
                if (queue.IsAddingCompleted)
                    return;

                fpregs floats = default;
                dbregs debug = default;

                try
                {
                    floats = GetFloatRegisters((uint)e.ThreadId);
                    debug = GetDebugRegisters((uint)e.ThreadId);
                }
                catch (Exception ex)
                {
                    System.Diagnostics.Trace.WriteLine($"{Prefix}: no registers for the stop at 0x{e.PC:X}: {ex.Message}");
                }

                if (floats.sv_xmm == null)
                    floats = ToFloats(null);

                if (e.WatchpointIndex >= 0)
                    debug.dr6 |= 1UL << e.WatchpointIndex;

                int signal = e.Type == DebugEventType.Exception && e.Signal != 0 ? e.Signal : SIGTRAP;
                callback?.Invoke((uint)e.ThreadId, (uint)(signal << 8 | 0x7F), e.ThreadName, ToRegs(e.Registers), floats, debug);
            }
        }

        public void ProcessStop() => SendDebug(() => api.StopProcess());

        public void ProcessResume() => SendDebug(() => api.ContinueProcess(signal: 0));

        public void ProcessKill()
        {
            SendDebug(() => api.KillProcess(Target(debuggedPid)));

            StopReporting();
            api.StopDebugEventListener();
        }

        public void SingleStep() => SendDebug(() => api.Step());

        public void ChangeBreakpoint(int index, bool enabled, ulong address)
        {
            CheckConnected();
            CheckDebugging();

            if (index < 0 || index >= MAX_BREAKPOINTS)
                throw new Exception($"{Prefix}: breakpoint index out of range");

            if (breakpoints.TryGetValue(index, out Breakpoint old))
            {
                if (enabled && old.Address == address)
                    return;

                if (!breakpoints.Any(b => b.Key != index && b.Value.Id == old.Id))
                    Send(() => api.RemoveBreakpoint(old.Id));

                breakpoints.Remove(index);
            }

            if (enabled)
                breakpoints[index] = Send(() => api.SetBreakpoint(address));
        }

        public void ChangeWatchpoint(int index, bool enabled, WATCHPT_LENGTH length, WATCHPT_BREAKTYPE breaktype, ulong address)
        {
            CheckConnected();
            CheckDebugging();

            if (index < 0 || index >= MAX_WATCHPOINTS)
                throw new Exception($"{Prefix}: watchpoint index out of range");

            if (!enabled)
            {
                Send(() => api.ClearWatchpoint(index));
                return;
            }

            int bytes = length == WATCHPT_LENGTH.DBREG_DR7_LEN_8 ? 8
                      : length == WATCHPT_LENGTH.DBREG_DR7_LEN_4 ? 4
                      : length == WATCHPT_LENGTH.DBREG_DR7_LEN_2 ? 2 : 1;

            WatchpointType type = breaktype == WATCHPT_BREAKTYPE.DBREG_DR7_EXEC ? WatchpointType.Execute
                                : breaktype == WATCHPT_BREAKTYPE.DBREG_DR7_WRONLY ? WatchpointType.Write
                                : WatchpointType.ReadWrite;

            Send(() => api.SetWatchpoint(address, bytes, type, BreakpointMode.Break, index));
        }

        public uint[] GetThreadList() => SendDebug(() => api.GetDebugThreads()).Select(t => (uint)t.Id).ToArray();

        public ThreadInfo GetThreadInfo(uint lwpid)
        {
            DebugThread thread = SendDebug(() => api.GetDebugThreads()).FirstOrDefault(t => t.Id == (int)lwpid)
                                 ?? throw StatusError(CMD_STATUS.CMD_ERROR, new Exception($"no thread {lwpid}"));

            return new ThreadInfo { pid = thread.Id, priority = thread.Priority, name = thread.Name };
        }

        public void StopThread(uint lwpid) => SendDebug(() => api.SuspendThread((int)lwpid));

        public void ResumeThread(uint lwpid) => SendDebug(() => api.ResumeThread((int)lwpid));

        public regs GetRegisters(uint lwpid) => ToRegs(SendDebug(() => api.GetRegisters((int)lwpid)));

        public void SetRegisters(uint lwpid, regs regs) => SendDebug(() => api.SetRegisters(new Dictionary<string, ulong>
        {
            ["RAX"] = regs.r_rax, ["RBX"] = regs.r_rbx, ["RCX"] = regs.r_rcx, ["RDX"] = regs.r_rdx,
            ["RSI"] = regs.r_rsi, ["RDI"] = regs.r_rdi, ["RBP"] = regs.r_rbp, ["RSP"] = regs.r_rsp,
            ["R8"] = regs.r_r8, ["R9"] = regs.r_r9, ["R10"] = regs.r_r10, ["R11"] = regs.r_r11,
            ["R12"] = regs.r_r12, ["R13"] = regs.r_r13, ["R14"] = regs.r_r14, ["R15"] = regs.r_r15,
            ["RIP"] = regs.r_rip, ["RFLAGS"] = regs.r_rflags, ["CS"] = regs.r_cs, ["SS"] = regs.r_ss,
        }, (int)lwpid));

        public fpregs GetFloatRegisters(uint lwpid) => ToFloats(SendDebug(() => api.GetFloatRegisters((int)lwpid)));

        public void SetFloatRegisters(uint lwpid, fpregs fpregs)
        {
            byte[] area = GetBytesFromObject(fpregs);

            try
            {
                SendDebug(() => api.SetFloatRegisterArea(area, (int)lwpid));
            }
            catch (Exception) when (area.Length > StateBitsOffset)
            {
                SendDebug(() => api.SetFloatRegisterArea(area.Take(StateBitsOffset).ToArray(), (int)lwpid));
            }
        }

        public dbregs GetDebugRegisters(uint lwpid)
        {
            DebugRegisters r = SendDebug(() => api.GetDebugRegisters((int)lwpid));
            return new dbregs { dr0 = r.DR0, dr1 = r.DR1, dr2 = r.DR2, dr3 = r.DR3, dr6 = r.DR6, dr7 = r.DR7 };
        }

        public void SetDebugRegisters(uint lwpid, dbregs dbregs) => SendDebug(() => api.SetDebugRegisters(new Dictionary<string, ulong>
        {
            ["DR0"] = dbregs.dr0, ["DR1"] = dbregs.dr1, ["DR2"] = dbregs.dr2, ["DR3"] = dbregs.dr3, ["DR7"] = dbregs.dr7,
        }));

        private static regs ToRegs(Registers r) => r == null ? default : new regs
        {
            r_rax = r.RAX, r_rbx = r.RBX, r_rcx = r.RCX, r_rdx = r.RDX,
            r_rsi = r.RSI, r_rdi = r.RDI, r_rbp = r.RBP, r_rsp = r.RSP,
            r_r8 = r.R8, r_r9 = r.R9, r_r10 = r.R10, r_r11 = r.R11,
            r_r12 = r.R12, r_r13 = r.R13, r_r14 = r.R14, r_r15 = r.R15,
            r_rip = r.RIP, r_rflags = r.RFLAGS, r_cs = r.CS, r_ss = r.SS,
            r_fs = (ushort)r.FS, r_gs = (ushort)r.GS, r_es = (ushort)r.ES, r_ds = (ushort)r.DS,
            r_trapno = (uint)r.TrapNo, r_err = (uint)r.Err,
        };

        private const int StOffset = 32, XmmOffset = 160, StateBitsOffset = 512, YmmOffset = 576;

        private static fpregs ToFloats(FloatRegisters r)
        {
            var area = new byte[Marshal.SizeOf(typeof(fpregs))];

            if (r != null)
            {
                BitConverter.GetBytes(r.FCW).CopyTo(area, 0);
                BitConverter.GetBytes(r.FSW).CopyTo(area, 2);
                area[4] = r.FTW;
                BitConverter.GetBytes(r.MXCSR).CopyTo(area, 24);

                PutHex(area, StOffset, r.ST, 10);
                PutHex(area, XmmOffset, r.XMM, 16);
                PutHex(area, YmmOffset, r.YMMHigh, 16);

                area[StateBitsOffset] = (byte)(r.YMMHigh.Length > 0 ? 7 : 3);
            }

            return (fpregs)GetObjectFromBytes(area, typeof(fpregs));
        }

        private static void PutHex(byte[] area, int offset, string[] values, int size)
        {
            for (int i = 0; i < values.Length; i++)
            {
                string hex = values[i].StartsWith("0x", StringComparison.OrdinalIgnoreCase) ? values[i].Substring(2) : values[i];
                hex = hex.PadLeft(size * 2, '0');

                for (int b = 0; b < size; b++)
                    area[offset + i * 16 + b] = byte.Parse(hex.Substring(hex.Length - 2 * (b + 1), 2), NumberStyles.HexNumber, CultureInfo.InvariantCulture);
            }
        }
    }
}
