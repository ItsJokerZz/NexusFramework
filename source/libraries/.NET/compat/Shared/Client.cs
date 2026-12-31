using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Net;
using System.Runtime.InteropServices;
using System.Text;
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
#if LIBFRAME4
        private const string Prefix = "libframe4";
#else
        private const string Prefix = "libdbg";
#endif

        private readonly Library api = new Library();
        private readonly string address;

        public bool IsConnected { get; private set; }

        private static T Wait<T>(Func<Task<T>> call) => Task.Run(call).GetAwaiter().GetResult();

        private static void Wait(Func<Task> call) => Task.Run(call).GetAwaiter().GetResult();

        private T Send<T>(Func<Task<T>> call)
        {
            CheckConnected();

            try
            {
                return Wait(call);
            }
            catch (NexusFrameworkException ex)
            {
                throw StatusError(CMD_STATUS.CMD_ERROR, ex);
            }
        }

        private void Send(Func<Task> call) => Send(async () =>
        {
            await call().ConfigureAwait(false);
            return true;
        });

        private static Exception StatusError(CMD_STATUS status, Exception cause = null)
        {
#if LIBFRAME4
            string text = $"{Prefix} status 0x{(uint)status:X} {status}";
#else
            string text = $"{Prefix} status {(uint)status:X}";
#endif
            return new Exception(cause == null ? text : $"{text} ({Explain(cause)})", cause);
        }

        private static string Explain(Exception ex)
            => ex is NexusApiException api && !string.IsNullOrEmpty(api.Detail) ? $"{api.Message}: {api.Detail}" : ex.Message;

        private static NotSupportedException Unsupported(string what)
            => new NotSupportedException($"{Prefix}: NexusFramework has no {what}.");

        private void CheckConnected()
        {
            if (!IsConnected)
                throw new Exception($"{Prefix}: not connected");
        }

        private static ProcessTarget Target(int pid) => ProcessTarget.Pid(pid);

        private void Open()
        {
            if (IsConnected)
                return;

            Wait(() => api.Connect(address));
            IsConnected = true;
        }

        private void Close(Func<Task> goodbye)
        {
            CheckConnected();
            EndDebugging();

            IsConnected = false;
            Wait(goodbye);
        }

        private static string Discover(int timeoutMs)
        {
            List<DiscoveredConsole> found = Wait(() => Library.DiscoverConsoles(timeoutMs));
            return (found.FirstOrDefault(c => c.NexusRunning) ?? found.FirstOrDefault(c => !c.Standby))?.IP;
        }

        public string GetLibraryDebugVersion() => LIBRARY_VERSION;

        public void Reboot()
        {
            Send(() => api.SetPowerState(PowerStates.Reboot));
            IsConnected = false;
        }

        public void Print(string str) => Send(() => api.LogMessage(str));

        public void Notify(int messageType, string message) => Send(() => api.SendNotification(message));

        private TargetInfo ReadTargetInfo()
        {
            Send(() => api.GetTargetInfo());
            return api.Target;
        }

        public ulong KernelBase() => Send(() => api.GetKernelBaseAddress());

        public byte[] KernelReadMemory(ulong address, int length)
            => InChunks(address, length, (at, size) => Send(() => api.ReadKernelMemory<byte[]>(at, size)));

        public void KernelWriteMemory(ulong address, byte[] data)
            => InChunks(address, data, (at, part) => Send(() => api.WriteKernelMemory(at, part)));

        public ProcessList GetProcessList()
        {
            Send(() => api.GetProcessList());

            var list = api.ProcessList;
            return new ProcessList(list.Count, list.Select(p => p.Exec).ToArray(), list.Select(p => p.PID).ToArray());
        }

        public ProcessInfo GetProcessInfo(int pid)
        {
            ProcessDetails details = Send(() => api.GetProcessDetails(Target(pid)));

            return new ProcessInfo
            {
                pid = details.PID,
                name = details.Name,
                path = details.Path,
                titleid = details.TitleId,
                contentid = details.ContentId,
            };
        }

        public ProcessMap GetProcessMaps(int pid)
        {
            var maps = Send(() => api.GetVirtualMemoryMaps(Target(pid))) ?? Array.Empty<Definitions.MemoryEntry>();

            return new ProcessMap(pid, maps.Select(m => new MemoryEntry
            {
                name = m.Name.StartsWith("(NoName)", StringComparison.Ordinal) ? string.Empty : m.Name,
                start = m.Start,
                end = m.End,
                offset = m.Offset,
                prot = m.Protection,
            }).ToArray());
        }

        public void ProcessExtStop(int pid) => Ext(() => api.SuspendProcess(Target(pid)));

        public void ProcessExtResume(int pid) => Ext(() => api.ResumeProcess(Target(pid)));

        public void ProcessExtKill(int pid) => Ext(() => api.KillProcess(Target(pid)));

        private const int StringChunk = 256;

        private const int TransferChunk = 16 * 1024 * 1024;

        public byte[] ReadMemory(int pid, ulong address, int length)
            => InChunks(address, length, (at, size) => Send(async () =>
            {
                try
                {
                    return await api.ReadMemoryPartial(at, size, Target(pid)).ConfigureAwait(false);
                }
                catch (NexusApiException ex) when (IsMissing(ex))
                {
                    return new byte[size];
                }
            }));

        public void WriteMemory(int pid, ulong address, byte[] data)
            => InChunks(address, data, (at, part) => Send(async () =>
            {
                try
                {
                    await api.WriteMemory(at, part, Target(pid)).ConfigureAwait(false);
                }
                catch (NexusApiException ex) when (IsMissing(ex))
                {
                    System.Diagnostics.Trace.WriteLine($"{Prefix}: write to 0x{at:X} in pid {pid} failed: {Explain(ex)}");
                }
            }));

        private static bool IsMissing(NexusApiException ex)
            => ex is NexusOperationFailedException || ex is NexusNotFoundException;

        private static byte[] InChunks(ulong address, int length, Func<ulong, uint, byte[]> read)
        {
            if (length <= 0)
                return Array.Empty<byte>();

            if (length <= TransferChunk)
                return read(address, (uint)length);

            var data = new byte[length];
            for (int done = 0; done < length;)
            {
                int size = Math.Min(TransferChunk, length - done);
                Buffer.BlockCopy(read(address + (ulong)done, (uint)size), 0, data, done, size);
                done += size;
            }

            return data;
        }

        private static void InChunks(ulong address, byte[] data, Action<ulong, byte[]> write)
        {
            for (int done = 0; done < data.Length;)
            {
                int size = Math.Min(TransferChunk, data.Length - done);
                write(address + (ulong)done, size == data.Length ? data : SubArray(data, done, size));
                done += size;
            }
        }

        public T ReadMemory<T>(int pid, ulong address)
        {
            if (typeof(T) == typeof(string))
                return (T)(object)ReadText(pid, address);

            if (typeof(T) == typeof(byte[]))
                throw new NotSupportedException("byte arrays are not supported, use ReadMemory(int pid, ulong address, int size)");

            return (T)GetObjectFromBytes(ReadMemory(pid, address, Marshal.SizeOf(typeof(T))), typeof(T));
        }

        public void WriteMemory<T>(int pid, ulong address, T value)
        {
            if (value is string text)
                WriteMemory(pid, address, Encoding.ASCII.GetBytes(text + "\0"));
            else if (value is byte[] bytes)
                WriteMemory(pid, address, bytes);
            else
                WriteMemory(pid, address, GetBytesFromObject(value));
        }

        private string ReadText(int pid, ulong address)
        {
            var text = new StringBuilder();

            while (true)
            {
                foreach (byte b in ReadMemory(pid, address, StringChunk))
                {
                    if (b == 0)
                        return text.ToString();

                    text.Append((char)b);
                }

                address += StringChunk;
            }
        }

        public ulong AllocateMemory(int pid, int length)
            => Send(() => api.AllocateMemory((uint)length, MemoryProtection.All, Target(pid)));

        public void FreeMemory(int pid, ulong address, int length)
            => Send(() => api.FreeMemory(address, (uint)length, Target(pid)));

        public void ChangeProtection(int pid, ulong address, uint length, VM_PROTECTIONS newProt)
            => Send(() => api.SetMemoryProtection(address, length, (MemoryProtection)((uint)newProt & 7), Target(pid)));

        private const ulong NoStub = 1;

        public ulong InstallRPC(int pid)
        {
            Send(() => api.GetProcessDetails(Target(pid)));
            return NoStub;
        }

        public ulong Call(int pid, ulong rpcstub, ulong address, params object[] args)
        {
            CheckConnected();

            if (args.Length > 6)
                throw new Exception($"{Prefix}: too many arguments");

            var registers = new object[6];
            for (int i = 0; i < registers.Length; i++)
                registers[i] = i < args.Length ? ToRegister(args[i]) : 0UL;

            return Send(() => api.RemoteCallMethod(Target(pid), address, false, registers));
        }

        private static ulong ToRegister(object arg)
        {
            switch (arg)
            {
                case char c: return c;
                case byte b: return b;
                case short s: return (ushort)s;
                case ushort us: return us;
                case int i: return (uint)i;
                case uint ui: return ui;
                case long l: return (ulong)l;
                case ulong ul: return ul;
#if LIBFRAME4
                case float f: return BitConverter.ToUInt32(BitConverter.GetBytes(f), 0);
                case double d: return (ulong)BitConverter.DoubleToInt64Bits(d);
#endif
                default:
                    throw new ArgumentException($"{Prefix}: a {arg?.GetType().Name ?? "null"} cannot be passed to Call.");
            }
        }

        private ulong StartElf(int pid, byte[] elf)
        {
            CheckConnected();

            string name = $"{Prefix}-{Guid.NewGuid():N}.elf";
            string local = Path.Combine(Path.GetTempPath(), name);
            string remote = "/data/NexusFramework/" + name;

            try
            {
                File.WriteAllBytes(local, elf);

                return Send(async () =>
                {
                    await api.UploadFile(local, remote).ConfigureAwait(false);

                    try
                    {
                        return (await api.LoadELF(remote, Target(pid)).ConfigureAwait(false)).Entry;
                    }
                    finally
                    {
                        try
                        {
                            await api.DeletePath(remote).ConfigureAwait(false);
                        }
                        catch (NexusFrameworkException)
                        {
                        }
                    }
                });
            }
            finally
            {
                File.Delete(local);
            }
        }

        public static string ConvertASCII(byte[] data, int offset)
        {
            int end = Array.IndexOf<byte>(data, 0, offset);
            return Encoding.ASCII.GetString(data, offset, (end < 0 ? data.Length : end) - offset);
        }

        public static byte[] SubArray(byte[] data, int offset, int length)
        {
            var bytes = new byte[length];
            Buffer.BlockCopy(data, offset, bytes, 0, length);
            return bytes;
        }

        public static object GetObjectFromBytes(byte[] buffer, Type type)
        {
            int size = Marshal.SizeOf(type);
            if (buffer.Length < size)
                throw new ArgumentException($"{buffer.Length} bytes are too few for a {type.Name} ({size}).", nameof(buffer));

            GCHandle pin = GCHandle.Alloc(buffer, GCHandleType.Pinned);
            try
            {
                return Marshal.PtrToStructure(pin.AddrOfPinnedObject(), type);
            }
            finally
            {
                pin.Free();
            }
        }

        public static byte[] GetBytesFromObject(object obj)
        {
            var bytes = new byte[Marshal.SizeOf(obj)];
            GCHandle pin = GCHandle.Alloc(bytes, GCHandleType.Pinned);
            try
            {
                Marshal.StructureToPtr(obj, pin.AddrOfPinnedObject(), false);
                return bytes;
            }
            finally
            {
                pin.Free();
            }
        }
    }
}
