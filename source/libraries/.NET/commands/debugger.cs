using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Linq;
using System.Text.Json;
using System.Threading;
using System.Threading.Tasks;
using static NexusFramework.Definitions;

namespace NexusFramework
{
    public class Instruction
    {
        public ulong Address { get; internal set; }
        public int Length { get; internal set; }
        public byte[] Bytes { get; internal set; } = Array.Empty<byte>();

        public string Text { get; internal set; } = string.Empty;

        public string Kind { get; internal set; } = "op";

        public ulong? Target { get; internal set; }

        public ulong? MemoryAddress { get; internal set; }

        public bool ReadsMemory { get; internal set; }

        public bool WritesMemory { get; internal set; }

        public bool Invalid { get; internal set; }
    }

    public partial class Library
    {
        public event EventHandler<DebugEvent>? DebugEventReceived;

        public event EventHandler<DebugEvent>? BreakpointHit;

        public event EventHandler<DebugEvent>? WatchpointHit;

        public event EventHandler<DebugEvent>? ProcessException;

        public event EventHandler<DebugEvent>? ProcessStopped;

        public event EventHandler<DebugEvent>? DebugSessionEnded;

        public event EventHandler<Exception>? DebugListenerError;

        private const int DebugPollWaitMs = 2000;

        private const int MaxListenerFailures = 30;

        private readonly object _listenerLock = new object();
        private CancellationTokenSource? _listener;

        public async Task<DebuggerStatus> AttachDebugger(ProcessTarget? process = null, bool stop = false, bool listen = true)
        {
            var status = ParseStatus(await CallAsync("debug_attach",
                Utilities.Query(Utilities.Proc(process), ("stop", stop))).ConfigureAwait(false));

            if (listen)
                StartDebugEventListener(status.LastEvent);

            return status;
        }

        public async Task<DebuggerStatus> DetachDebugger()
        {
            var status = ParseStatus(await CallAsync("debug_detach").ConfigureAwait(false));
            StopDebugEventListener();
            return status;
        }

        public async Task<DebuggerStatus> GetDebuggerStatus()
            => ParseStatus(await CallAsync("debug_status").ConfigureAwait(false));

        public async Task<DebuggerStatus> StopProcess()
            => ParseStatus(await CallAsync("debug_stop").ConfigureAwait(false));

        public async Task<DebuggerStatus> ContinueProcess(int? signal = null)
            => ParseStatus(await CallAsync("debug_resume", Utilities.Query(("signal", signal))).ConfigureAwait(false));

        public async Task<DebugEvent> Step(int? threadId = null, int count = 1)
            => ParseEvent(await CallAsync("debug_step",
                Utilities.Query(("thread", threadId), ("count", count)), TimeSpan.FromMinutes(2)).ConfigureAwait(false));

        public async Task<(List<DebugEvent> Events, ulong Next)> GetDebugEvents(ulong after = 0, int waitMs = 0, int max = 64)
        {
            var json = await CallAsync("debug_events",
                Utilities.Query(("after", after), ("wait", waitMs), ("max", max)),
                TimeSpan.FromMilliseconds(waitMs + 15000)).ConfigureAwait(false);

            return (Json.List(json, "EVENTS", ParseEvent), Json.ULong(json, "NEXT"));
        }

        public bool IsDebugListenerRunning
        {
            get { lock (_listenerLock) return _listener != null; }
        }

        public void StartDebugEventListener(ulong afterEvent = 0)
        {
            lock (_listenerLock)
            {
                if (_listener != null)
                    return;

                var cts = new CancellationTokenSource();
                _listener = cts;
                _ = Task.Run(() => DebugListenLoop(cts, afterEvent));
            }
        }

        public void StopDebugEventListener()
        {
            CancellationTokenSource? cts;

            lock (_listenerLock)
            {
                cts = _listener;
                _listener = null;
            }

            try
            {
                cts?.Cancel();
            }
            catch (ObjectDisposedException)
            {
            }
        }

        private async Task DebugListenLoop(CancellationTokenSource cts, ulong cursor)
        {
            CancellationToken token = cts.Token;
            int failures = 0;

            try
            {
                while (!token.IsCancellationRequested)
                {
                    try
                    {
                        var json = await Utilities.RequestJsonAsync(Target, "debug_events",
                            Utilities.Query(("after", cursor), ("wait", DebugPollWaitMs), ("max", 256)),
                            TimeSpan.FromMilliseconds(DebugPollWaitMs + 15000), token).ConfigureAwait(false);

                        failures = 0;

                        foreach (var ev in Json.List(json, "EVENTS", ParseEvent))
                        {
                            if (token.IsCancellationRequested)
                                return;

                            Dispatch(ev);
                        }

                        cursor = Json.ULong(json, "NEXT");
                    }
                    catch (OperationCanceledException) when (token.IsCancellationRequested)
                    {
                        return;
                    }
                    catch (Exception ex)
                    {
                        Raise(DebugListenerError, ex);

                        if (++failures >= MaxListenerFailures)
                            return;

                        try
                        {
                            await Task.Delay(Math.Min(2000, 200 * failures), token).ConfigureAwait(false);
                        }
                        catch (OperationCanceledException)
                        {
                            return;
                        }
                    }
                }
            }
            finally
            {
                lock (_listenerLock)
                {
                    if (_listener == cts)
                        _listener = null;
                }

                cts.Dispose();
            }
        }

        private void Dispatch(DebugEvent ev)
        {
            Raise(DebugEventReceived, ev);

            switch (ev.Type)
            {
                case DebugEventType.Breakpoint:
                case DebugEventType.Trace:
                    Raise(BreakpointHit, ev);
                    break;
                case DebugEventType.Watchpoint:
                case DebugEventType.WatchTrace:
                    Raise(WatchpointHit, ev);
                    break;
                case DebugEventType.Exception:
                    Raise(ProcessException, ev);
                    break;
                case DebugEventType.Stopped:
                case DebugEventType.Step:
                case DebugEventType.Signal:
                    Raise(ProcessStopped, ev);
                    break;
                case DebugEventType.Exited:
                case DebugEventType.Detached:
                    Raise(DebugSessionEnded, ev);
                    break;
            }
        }

        private void Raise<T>(EventHandler<T>? handler, T args)
        {
            try
            {
                handler?.Invoke(this, args);
            }
            catch (Exception ex)
            {
                Debug.WriteLine($"[Debugger] event handler threw: {ex}");
            }
        }

        public async Task<List<DebugThread>> GetDebugThreads()
        {
            var json = await CallAsync("debug_threads").ConfigureAwait(false);

            return Json.List(json, "THREADS", t => new DebugThread
            {
                Id = Json.Int(t, "ID"),
                Name = Json.Str(t, "NAME"),
                Suspended = Json.Bool(t, "SUSPENDED"),
                IsStopThread = Json.Bool(t, "STOP_THREAD"),
                PC = Json.ULong(t, "PC"),
                SP = Json.ULong(t, "SP"),
                Priority = Json.Int(t, "PRIORITY"),
                WaitChannel = Json.Str(t, "WAIT"),
            });
        }

        public Task SuspendThread(int threadId)
            => CallAsync("debug_suspend_thread", Utilities.Query(("thread", threadId)));

        public Task ResumeThread(int threadId)
            => CallAsync("debug_resume_thread", Utilities.Query(("thread", threadId)));

        public async Task<Registers> GetRegisters(int? threadId = null)
        {
            var json = await CallAsync("debug_get_regs", Utilities.Query(("thread", threadId))).ConfigureAwait(false);
            return ParseRegisters(Json.Get(json, "REGS"));
        }

        public async Task<Registers> SetRegisters(IDictionary<string, ulong> values, int? threadId = null)
        {
            var body = values.ToDictionary(kv => kv.Key.ToUpperInvariant(), kv => (object)Utilities.Hex(kv.Value));

            if (threadId != null)
                body["thread"] = threadId.Value;

            var json = await PostAsync("debug_set_regs", body).ConfigureAwait(false);
            return ParseRegisters(Json.Get(json, "REGS"));
        }

        public Task<Registers> SetRegister(string name, ulong value, int? threadId = null)
            => SetRegisters(new Dictionary<string, ulong> { [name] = value }, threadId);

        public async Task<FloatRegisters> GetFloatRegisters(int? threadId = null)
        {
            var json = await CallAsync("debug_get_fpregs", Utilities.Query(("thread", threadId))).ConfigureAwait(false);
            return ParseFloatRegisters(json);
        }

        public async Task<FloatRegisters> SetFloatRegisters(IDictionary<string, string> values, int? threadId = null)
        {
            var body = values.ToDictionary(kv => kv.Key.ToUpperInvariant(), kv => (object)kv.Value);

            if (threadId != null)
                body["thread"] = threadId.Value;

            return ParseFloatRegisters(await PostAsync("debug_set_fpregs", body).ConfigureAwait(false));
        }

        public Task<FloatRegisters> SetFloatRegister(string name, byte[] value, int? threadId = null)
            => SetFloatRegisters(new Dictionary<string, string> { [name] = "0x" + Utilities.ToHex(Enumerable.Reverse(value).ToArray()) }, threadId);

        public Task<FloatRegisters> SetFloatRegister(string name, float value, int? threadId = null)
            => SetFloatRegister(name, BitConverter.GetBytes(value), threadId);

        public Task<FloatRegisters> SetFloatRegister(string name, double value, int? threadId = null)
            => SetFloatRegister(name, BitConverter.GetBytes(value), threadId);

        public async Task<FloatRegisters> SetFloatRegisterArea(byte[] area, int? threadId = null)
        {
            var body = new Dictionary<string, object> { ["raw_data"] = Utilities.ToHex(area) };

            if (threadId != null)
                body["thread"] = threadId.Value;

            return ParseFloatRegisters(await PostAsync("debug_set_fpregs", body).ConfigureAwait(false));
        }

        private static FloatRegisters ParseFloatRegisters(System.Text.Json.JsonElement json)
        {
            return new FloatRegisters
            {
                ThreadId = Json.Int(json, "THREAD"),
                FCW = (ushort)Json.ULong(json, "FCW"),
                FSW = (ushort)Json.ULong(json, "FSW"),
                FTW = (byte)Json.ULong(json, "FTW"),
                MXCSR = (uint)Json.ULong(json, "MXCSR"),
                ST = Json.StrArray(json, "ST"),
                XMM = Json.StrArray(json, "XMM"),
                YMMHigh = Json.StrArray(json, "YMM_HIGH"),
            };
        }

        public async Task<DebugRegisters> GetDebugRegisters(int? threadId = null)
        {
            var json = await CallAsync("debug_get_dbregs", Utilities.Query(("thread", threadId))).ConfigureAwait(false);
            return ParseDebugRegisters(json);
        }

        public async Task<DebugRegisters> SetDebugRegisters(IDictionary<string, ulong> values)
        {
            var body = values.ToDictionary(kv => kv.Key.ToUpperInvariant(), kv => (object)Utilities.Hex(kv.Value));
            return ParseDebugRegisters(await PostAsync("debug_set_dbregs", body).ConfigureAwait(false));
        }

        public async Task<SegmentBases> GetSegmentBases(int? threadId = null)
            => ParseSegmentBases(await CallAsync("debug_get_segments", Utilities.Query(("thread", threadId))).ConfigureAwait(false));

        public async Task<SegmentBases> SetSegmentBases(ulong? fs = null, ulong? gs = null, int? threadId = null)
            => ParseSegmentBases(await CallAsync("debug_set_segments", Utilities.Query(("thread", threadId),
                ("FS_BASE", fs is ulong f ? Utilities.Hex(f) : null),
                ("GS_BASE", gs is ulong g ? Utilities.Hex(g) : null))).ConfigureAwait(false));

        private static SegmentBases ParseSegmentBases(System.Text.Json.JsonElement json) => new SegmentBases
        {
            ThreadId = Json.Int(json, "THREAD"),
            FS = Json.Hex(json, "FS_BASE"),
            GS = Json.Hex(json, "GS_BASE"),
        };

        private static DebugRegisters ParseDebugRegisters(System.Text.Json.JsonElement json)
        {
            return new DebugRegisters
            {
                ThreadId = Json.Int(json, "THREAD"),
                DR0 = Json.ULong(json, "DR0"),
                DR1 = Json.ULong(json, "DR1"),
                DR2 = Json.ULong(json, "DR2"),
                DR3 = Json.ULong(json, "DR3"),
                DR6 = Json.ULong(json, "DR6"),
                DR7 = Json.ULong(json, "DR7"),
            };
        }

        public async Task<Breakpoint> SetBreakpoint(ulong address, BreakpointMode mode = BreakpointMode.Break, bool enabled = true,
                                                    string? condition = null, int? threadId = null, ulong skip = 0)
            => ParseBreakpoint(await CallAsync("debug_bp_add",
                Utilities.Query(("address", Utilities.Hex(address)), ("mode", ModeName(mode)), ("enabled", enabled),
                                ("condition", condition), ("thread", threadId),
                                ("skip", skip == 0 ? null : (object)skip))).ConfigureAwait(false));

        public Task RemoveBreakpoint(int id)
            => CallAsync("debug_bp_remove", Utilities.Query(("id", id)));

        public Task RemoveBreakpointAt(ulong address)
            => CallAsync("debug_bp_remove", Utilities.Query(("address", Utilities.Hex(address))));

        public Task ClearBreakpoints()
            => CallAsync("debug_bp_remove", Utilities.Query(("all", true)));

        public async Task<Breakpoint> EnableBreakpoint(int id, bool enable = true)
            => ParseBreakpoint(await CallAsync("debug_bp_enable",
                Utilities.Query(("id", id), ("enable", enable))).ConfigureAwait(false));

        public async Task<List<Breakpoint>> GetBreakpoints()
            => Json.List(await CallAsync("debug_bp_list").ConfigureAwait(false), "LIST", ParseBreakpoint);

        public async Task<Watchpoint> SetWatchpoint(ulong address, int length = 4, WatchpointType type = WatchpointType.Write,
                                                    BreakpointMode mode = BreakpointMode.Break, int? index = null,
                                                    WatchpointMethod method = WatchpointMethod.Auto)
        {
            string access = type switch
            {
                WatchpointType.Execute => "exec",
                WatchpointType.ReadWrite => "rw",
                _ => "write"
            };

            return ParseWatchpoint(await CallAsync("debug_wp_set",
                Utilities.Query(("index", index), ("address", Utilities.Hex(address)), ("length", length),
                                ("type", access), ("mode", ModeName(mode)),
                                ("method", method.ToString().ToLowerInvariant()))).ConfigureAwait(false));
        }

        public Task ClearWatchpoint(int index)
            => CallAsync("debug_wp_clear", Utilities.Query(("index", index)));

        public Task ClearWatchpoints()
            => CallAsync("debug_wp_clear", Utilities.Query(("all", true)));

        public async Task<List<Watchpoint>> GetWatchpoints()
            => Json.List(await CallAsync("debug_wp_list").ConfigureAwait(false), "LIST", ParseWatchpoint);

        public async Task<Dictionary<ulong, int>> FindWhatWrites(ulong address, int length, TimeSpan duration, bool readsToo = false)
        {
            var hits = new Dictionary<ulong, int>();
            var wp = await SetWatchpoint(address, length,
                readsToo ? WatchpointType.ReadWrite : WatchpointType.Write, BreakpointMode.Trace).ConfigureAwait(false);

            try
            {
                var deadline = DateTime.UtcNow + duration;
                ulong cursor = (await GetDebuggerStatus().ConfigureAwait(false)).LastEvent;

                while (DateTime.UtcNow < deadline)
                {
                    int wait = (int)Math.Max(0, Math.Min(2000, (deadline - DateTime.UtcNow).TotalMilliseconds));
                    var (events, next) = await GetDebugEvents(cursor, wait, 512).ConfigureAwait(false);
                    cursor = next;

                    foreach (var e in events.Where(e => e.WatchpointIndex == wp.Index &&
                                                        (e.Type == DebugEventType.WatchTrace || e.Type == DebugEventType.Watchpoint)))
                        hits[e.PC] = hits.TryGetValue(e.PC, out int n) ? n + 1 : 1;
                }
            }
            finally
            {
                await ClearWatchpoint(wp.Index).ConfigureAwait(false);
            }

            return hits;
        }

        public async Task<List<Instruction>> DecodeInstructions(ulong address, int count = 1, ProcessTarget? process = null)
        {
            var json = await CallAsync("decode_insn",
                Utilities.Query(Utilities.Proc(process), ("address", Utilities.Hex(address)), ("count", count))).ConfigureAwait(false);

            return ParseInstructions(json);
        }

        public async Task<List<Instruction>> DecodeInstructions(byte[] code, ulong address = 0)
        {
            var json = await PostAsync("decode_insn", new Dictionary<string, string>
            {
                ["bytes"] = Utilities.ToHex(code),
                ["address"] = Utilities.Hex(address),
            }).ConfigureAwait(false);

            return ParseInstructions(json);
        }

        private static List<Instruction> ParseInstructions(System.Text.Json.JsonElement json)
            => Json.List(json, "LIST", i => new Instruction
            {
                Address = Json.Hex(i, "ADDRESS"),
                Length = Json.Int(i, "LENGTH"),
                Bytes = Utilities.FromHex(Json.Str(i, "BYTES")),
                Text = Json.Str(i, "TEXT"),
                Kind = Json.Str(i, "KIND", "op"),
                Target = Json.Has(i, "TARGET") ? Json.Hex(i, "TARGET") : (ulong?)null,
                MemoryAddress = Json.Has(i, "MEMORY") ? Json.Hex(i, "MEMORY") : (ulong?)null,
                ReadsMemory = Json.Bool(i, "READS"),
                WritesMemory = Json.Bool(i, "WRITES"),
                Invalid = Json.Bool(i, "ERROR"),
            });

        public Task<AssembledCode> Assemble(string text, ulong address = 0) => Assemble(text, address, false, null);

        public Task<AssembledCode> WriteAssembly(ulong address, string text, ProcessTarget? process = null)
            => Assemble(text, address, true, process);

        private async Task<AssembledCode> Assemble(string text, ulong address, bool write, ProcessTarget? process)
        {
            var body = new Dictionary<string, string>
            {
                ["text"] = text,
                ["address"] = Utilities.Hex(address),
                ["write"] = write ? "1" : "0",
            };
            Utilities.AddProc(body, process);

            var json = await PostAsync("assemble", body).ConfigureAwait(false);

            return new AssembledCode
            {
                Address = Json.Hex(json, "ADDRESS"),
                Bytes = Utilities.FromHex(Json.Str(json, "BYTES")),
                Instructions = Json.Int(json, "COUNT"),
            };
        }

        public async Task<List<CallFrame>> GetCallFrames(int? threadId = null, int max = 32)
        {
            var json = await CallAsync("debug_backtrace",
                Utilities.Query(("thread", threadId), ("max", max), ("data", true))).ConfigureAwait(false);

            return Json.List(json, "FRAMES", f => new CallFrame
            {
                PC = Json.Hex(f, "PC"),
                SP = Json.Hex(f, "SP"),
                FP = Json.Hex(f, "FP"),
                Locals = Utilities.FromHex(Json.Str(f, "LOCALS")),
                CodeAddress = Json.Hex(f, "CODE_ADDRESS"),
                Code = Utilities.FromHex(Json.Str(f, "CODE")),
            });
        }

        public async Task<List<ulong>> GetCallStack(int? threadId = null, int max = 32)
        {
            var json = await CallAsync("debug_backtrace", Utilities.Query(("thread", threadId), ("max", max))).ConfigureAwait(false);
            return Json.List(json, "FRAMES", f => Json.Hex(f, "PC"));
        }

        public async Task<DebuggerStatus> RunTo(ulong address)
        {
            var existing = await GetBreakpoints().ConfigureAwait(false);
            if (!existing.Any(b => b.Address == address && b.Enabled))
                await SetBreakpoint(address, BreakpointMode.Once).ConfigureAwait(false);

            return await ContinueProcess().ConfigureAwait(false);
        }

        public Task<DebugEvent> StepOver(int? threadId = null, int? waitMs = null)
            => StepFar("over", threadId, waitMs);

        public Task<DebugEvent> StepOut(int? threadId = null, int? waitMs = null)
            => StepFar("out", threadId, waitMs);

        private async Task<DebugEvent> StepFar(string mode, int? threadId, int? waitMs)
            => ParseEvent(await CallAsync("debug_step",
                Utilities.Query(("mode", mode), ("thread", threadId), ("wait", waitMs)),
                TimeSpan.FromSeconds(30)).ConfigureAwait(false));

        public async Task<ProcessDump> DumpProcess(bool full = false)
        {
            var json = await CallAsync("debug_dump", Utilities.Query(("full", full)),
                full ? TimeSpan.FromMinutes(30) : TimeSpan.FromMinutes(1)).ConfigureAwait(false);

            return new ProcessDump
            {
                Path = Json.Str(json, "PATH"),
                ReportPath = Json.Str(json, "REPORT"),
                Size = Json.ULong(json, "SIZE"),
                Full = Json.Bool(json, "FULL"),
                Threads = Json.Int(json, "THREADS"),
            };
        }

        public async Task<bool> SetCrashDumps(bool on)
            => Json.Bool(await CallAsync("debug_crash_dumps", Utilities.Query(("on", on))).ConfigureAwait(false), "ON");

        private static Registers ParseRegisters(JsonElement r)
        {
            ulong Get(string name) => Json.ULong(r, name);

            return new Registers
            {
                RAX = Get("RAX"), RBX = Get("RBX"), RCX = Get("RCX"), RDX = Get("RDX"),
                RSI = Get("RSI"), RDI = Get("RDI"), RBP = Get("RBP"), RSP = Get("RSP"),
                R8 = Get("R8"), R9 = Get("R9"), R10 = Get("R10"), R11 = Get("R11"),
                R12 = Get("R12"), R13 = Get("R13"), R14 = Get("R14"), R15 = Get("R15"),
                RIP = Get("RIP"), RFLAGS = Get("RFLAGS"), CS = Get("CS"), SS = Get("SS"),
                FS = Get("FS"), GS = Get("GS"), ES = Get("ES"), DS = Get("DS"),
                TrapNo = Get("TRAPNO"), Err = Get("ERR"),
            };
        }

        private static DebugState ParseState(string s) => s switch
        {
            "RUNNING" => DebugState.Running,
            "STOPPED" => DebugState.Stopped,
            _ => DebugState.Detached
        };

        private static BreakpointMode ParseMode(string s) => s switch
        {
            "TRACE" => BreakpointMode.Trace,
            "ONCE" => BreakpointMode.Once,
            _ => BreakpointMode.Break
        };

        private static string ModeName(BreakpointMode mode) => mode switch
        {
            BreakpointMode.Trace => "trace",
            BreakpointMode.Once => "once",
            _ => "break"
        };

        private static DebugEventType ParseEventType(string s) => s switch
        {
            "ATTACHED" => DebugEventType.Attached,
            "DETACHED" => DebugEventType.Detached,
            "EXITED" => DebugEventType.Exited,
            "BREAKPOINT" => DebugEventType.Breakpoint,
            "TRACE" => DebugEventType.Trace,
            "WATCHPOINT" => DebugEventType.Watchpoint,
            "WATCH_TRACE" => DebugEventType.WatchTrace,
            "EXCEPTION" => DebugEventType.Exception,
            "SIGNAL" => DebugEventType.Signal,
            "STOPPED" => DebugEventType.Stopped,
            "STEP" => DebugEventType.Step,
            _ => DebugEventType.Unknown
        };

        private static DebuggerStatus ParseStatus(JsonElement json)
        {
            var regs = Json.Get(json, "REGS");

            return new DebuggerStatus
            {
                Attached = Json.Bool(json, "ATTACHED"),
                PID = Json.Int(json, "PID"),
                State = ParseState(Json.Str(json, "STATE")),
                ThreadId = Json.Int(json, "THREAD"),
                PC = Json.ULong(json, "PC"),
                Signal = Json.Int(json, "SIGNAL"),
                Breakpoints = Json.Int(json, "BREAKPOINTS"),
                Watchpoints = Json.Int(json, "WATCHPOINTS"),
                LastEvent = Json.ULong(json, "LAST_EVENT"),
                CrashDumps = Json.Bool(json, "CRASH_DUMPS"),
                Registers = regs.ValueKind == JsonValueKind.Object ? ParseRegisters(regs) : null,
            };
        }

        private static DebugEvent ParseEvent(JsonElement e)
        {
            string raw = Json.Str(e, "TYPE");
            var regs = Json.Get(e, "REGS");

            var ev = new DebugEvent
            {
                Id = Json.ULong(e, "ID"),
                RawType = raw,
                Type = ParseEventType(raw),
                PID = Json.Int(e, "PID"),
                ThreadId = Json.Int(e, "THREAD"),
                ThreadName = Json.Str(e, "THREAD_NAME"),
                PC = Json.ULong(e, "PC"),
                Address = Json.ULong(e, "ADDRESS"),
                BreakpointId = Json.Int(e, "BREAKPOINT"),
                Hits = Json.ULong(e, "HITS"),
                Signal = Json.Int(e, "SIGNAL"),
                FaultAddress = Json.ULong(e, "FAULT_ADDRESS"),
                Reason = Json.Str(e, "REASON", Json.Str(e, "OUTCOME")),
                DumpPath = Json.Str(e, "DUMP"),
                Time = Json.ULong(e, "TIME"),
                Registers = regs.ValueKind == JsonValueKind.Object ? ParseRegisters(regs) : null,
            };

            if (Json.Has(e, "INDEX"))
                ev.WatchpointIndex = Json.Int(e, "INDEX");

            return ev;
        }

        private static Breakpoint ParseBreakpoint(JsonElement b) => new Breakpoint
        {
            Id = Json.Int(b, "ID"),
            Address = Json.ULong(b, "ADDRESS"),
            Enabled = Json.Bool(b, "ENABLED"),
            Armed = Json.Bool(b, "ARMED"),
            Original = (byte)Json.ULong(b, "ORIGINAL"),
            Mode = ParseMode(Json.Str(b, "MODE")),
            Hits = Json.ULong(b, "HITS"),
            Condition = Json.Str(b, "CONDITION"),
            ThreadId = Json.Int(b, "THREAD"),
            Skip = Json.ULong(b, "SKIP"),
        };

        private static Watchpoint ParseWatchpoint(JsonElement w) => new Watchpoint
        {
            Index = Json.Int(w, "INDEX"),
            Used = Json.Bool(w, "USED"),
            Address = Json.ULong(w, "ADDRESS"),
            Length = Json.Int(w, "LENGTH"),
            Type = Json.Str(w, "ACCESS") switch
            {
                "EXECUTE" => WatchpointType.Execute,
                "READWRITE" => WatchpointType.ReadWrite,
                _ => WatchpointType.Write
            },
            Mode = ParseMode(Json.Str(w, "MODE")),
            Method = Json.Str(w, "METHOD") == "page" ? WatchpointMethod.Page : WatchpointMethod.Hardware,
            Hits = Json.ULong(w, "HITS"),
        };
    }
}
