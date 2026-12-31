using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.Json;
using System.Threading.Tasks;
using static NexusFramework.Definitions;

namespace NexusFramework
{
    public class MemoryAllocation
    {
        public int Pid { get; internal set; }
        public string ProcessName { get; internal set; } = string.Empty;
        public string TitleId { get; internal set; } = string.Empty;
        public ulong Address { get; internal set; }

        public ulong Length { get; internal set; }

        public MemoryProtection Protection { get; internal set; }
        public TimeSpan Age { get; internal set; }
        public override string ToString() => $"0x{Address:X} ({Length:N0} bytes, PID {Pid})";
    }

    public partial class Library
    {
        private static readonly TimeSpan KernelSearchTimeout = TimeSpan.FromMinutes(5);

        public Task<ulong> AllocateMemory(uint length) => AllocateMemory(length, MemoryProtection.ReadWrite);

        public async Task<ulong> AllocateMemory(uint length, MemoryProtection protection, ProcessTarget? process = null, ulong? address = null)
        {
            var response = await CallAsync("allocate_memory",
                Utilities.Query(Utilities.Proc(process), ("length", length), ("prot", (uint)protection & 7),
                    ("address", address is ulong wanted ? Utilities.Hex(wanted) : null))).ConfigureAwait(false);

            if (response.ValueKind == JsonValueKind.String && Json.TryParseHex(response.GetString(), out ulong mapped))
                return mapped;

            throw new InvalidResponseException("'allocate_memory' did not return an address.");
        }

        public async Task<bool> FreeMemory(ulong address, uint length, ProcessTarget? process = null)
        {
            string text = await CallTextAsync("free_memory",
                Utilities.Query(Utilities.Proc(process), ("address", Utilities.Hex(address)), ("length", length))).ConfigureAwait(false);

            text = text.Trim().Trim('"');
            return text.Length > 0 && !text.StartsWith("{");
        }

        public async Task<List<MemoryAllocation>> GetAllocations(ProcessTarget? process = null)
        {
            var json = await CallAsync("list_allocations", Utilities.Query(Utilities.Proc(process))).ConfigureAwait(false);

            return Json.List(json, "LIST", a => new MemoryAllocation
            {
                Pid = Json.Int(a, "PID"),
                ProcessName = Json.Str(a, "NAME"),
                TitleId = Json.Str(a, "TID"),
                Address = Json.Hex(a, "ADDRESS"),
                Length = Json.ULong(a, "LENGTH"),
                Protection = (MemoryProtection)(Json.UInt(a, "PROT") & 7),
                Age = TimeSpan.FromSeconds(Json.Long(a, "AGE")),
            });
        }

        public async Task SetMemoryProtection(ulong address, uint length, MemoryProtection protection = MemoryProtection.Default, ProcessTarget? process = null)
        {
            await CallAsync("memory_protection",
                Utilities.Query(Utilities.Proc(process), ("address", Utilities.Hex(address)), ("length", length), ("prot", (uint)protection))).ConfigureAwait(false);
        }

        public async Task<MemoryEntry[]?> GetVirtualMemoryMaps(ProcessTarget? process = null)
        {
            var json = await CallAsync("get_vm_maps", Utilities.Query(Utilities.Proc(process), ("list", true))).ConfigureAwait(false);

            if (Json.Get(json, "MAPS").ValueKind != JsonValueKind.Array)
                return null;

            return Json.List(json, "MAPS", m => new MemoryEntry
            {
                Name = Json.Str(m, "NAME"),
                Start = Json.ULong(m, "START"),
                End = Json.ULong(m, "END"),
                Offset = Json.ULong(m, "OFFSET"),
                Protection = Json.UInt(m, "PROT"),
            }).ToArray();
        }

        public Task<T> ReadMemory<T>(ulong address, uint? length = null, ProcessTarget? process = null)
            => ReadValue<T>("read_memory", address, length, process);

        public Task<byte[]> ReadMemoryPartial(ulong address, uint length, ProcessTarget? process = null)
            => CallBytesAsync("read_memory",
                Utilities.Query(Utilities.Proc(process), ("address", Utilities.Hex(address)), ("length", length), ("partial", true)));

        public Task<T> WriteMemory<T>(ulong address, T value) => WriteMemory(address, value, null);

        public async Task<T> WriteMemory<T>(ulong address, T value, ProcessTarget? process)
        {
            byte[] data = ValueToBytes(value);
            Utilities.CheckHexDataSize(data.Length, nameof(value), "The data to write");

            var body = new Dictionary<string, string>
            {
                ["address"] = Utilities.Hex(address),
                ["data"] = Utilities.ToHex(data),
            };
            Utilities.AddProc(body, process);

            await PostAsync("write_memory", body).ConfigureAwait(false);
            return value;
        }

        public async Task<ulong> ResolvePointerChain(ulong baseAddress, IEnumerable<long> offsets, ProcessTarget? process = null)
        {
            ulong address = baseAddress;
            int level = 0;

            foreach (long offset in offsets)
            {
                address = await ReadMemory<ulong>(address, null, process).ConfigureAwait(false);

                if (address == 0)
                    throw new NexusFrameworkException($"Null pointer at level {level} of the chain.");

                address = unchecked((ulong)((long)address + offset));
                level++;
            }

            return address;
        }

        public async Task<string> DumpModule(string savePath, string? module = null, ProcessTarget? process = null)
        {
            byte[] data = await CallBytesAsync("dump_module",
                Utilities.Query(Utilities.Proc(process), ("module", module)), TimeSpan.FromMinutes(10)).ConfigureAwait(false);

            await Utilities.WriteFileAsync(savePath, data).ConfigureAwait(false);
            return savePath;
        }

        public async Task<ulong> GetKernelBaseAddress()
        {
            var response = await CallAsync("get_kern_base").ConfigureAwait(false);
            return response.ValueKind == JsonValueKind.String ? Json.ParseHex(response.GetString()) : 0;
        }

        public async Task<KernelLayout> GetKernelLayout()
        {
            var json = await CallAsync("get_kern_layout").ConfigureAwait(false);

            return new KernelLayout
            {
                Text = Json.Hex(json, "TEXT"),
                Data = Json.Hex(json, "DATA"),
                DataEnd = Json.Hex(json, "DATA_END"),
                Dmap = Json.Hex(json, "DMAP"),
                KernelPatches = Json.Bool(json, "KERNEL_PATCHES"),
                CodePagesOpen = Json.Bool(json, "CODE_PAGES_OPEN"),
                CodeOpen = Json.Bool(json, "CODE_OPEN"),
            };
        }

        public async Task<ulong> ReadMSR(uint register)
            => Json.Hex(await CallAsync("read_msr", Utilities.Query(("register", Utilities.Hex(register)))).ConfigureAwait(false), "VALUE");

        public async Task<KernelSearch> FindKernelMemory(string pattern, ulong? address = null, ulong? length = null, int max = 100)
        {
            var json = await CallAsync("find_kern_memory",
                Utilities.Query(("pattern", pattern), ("address", address == null ? null : Utilities.Hex(address.Value)),
                                ("length", length), ("max", max)), KernelSearchTimeout).ConfigureAwait(false);

            return new KernelSearch
            {
                Results = Json.List(json, "RESULTS", r => Json.ParseHex(r.GetString())),
                Scanned = Json.ULong(json, "SCANNED"),
                Skipped = Json.ULong(json, "SKIPPED"),
                Truncated = Json.Bool(json, "TRUNCATED"),
            };
        }

        public Task<T> ReadKernelMemory<T>(ulong address, uint? length = null)
            => ReadValue<T>("read_kern_memory", address, length, null);

        public async Task<T> WriteKernelMemory<T>(ulong address, T value)
        {
            byte[] data = ValueToBytes(value);
            Utilities.CheckHexDataSize(data.Length, nameof(value), "The data to write");

            var body = new Dictionary<string, string>
            {
                ["address"] = Utilities.Hex(address),
                ["data"] = Utilities.ToHex(data),
            };

            await PostAsync("write_kern_memory", body).ConfigureAwait(false);
            return value;
        }

        public async Task<byte[]?[]> ReadMemoryBatch(IEnumerable<MemoryRange> ranges, ProcessTarget? process = null)
        {
            var body = BatchBody(process, ranges.Select(r => new Dictionary<string, object>
            {
                ["address"] = Utilities.Hex(r.Address),
                ["length"] = r.Length,
            }));

            var json = await PostAsync("read_many", body).ConfigureAwait(false);
            return Json.List(json, "LIST", v => v.ValueKind == JsonValueKind.String ? Utilities.FromHex(v.GetString()!) : null).ToArray();
        }

        public async Task<Dictionary<int, string>> WriteMemoryBatch(IEnumerable<MemoryWrite> writes, ProcessTarget? process = null)
        {
            var body = BatchBody(process, writes.Select(w => new Dictionary<string, object>
            {
                ["address"] = Utilities.Hex(w.Address),
                ["data"] = Utilities.ToHex(w.Data),
            }));

            var json = await PostAsync("write_many", body).ConfigureAwait(false);
            return Json.List(json, "FAILED", f => (Json.Int(f, "INDEX"), Json.Str(f, "REASON")))
                       .ToDictionary(f => f.Item1, f => f.Item2);
        }

        private static Dictionary<string, object> BatchBody(ProcessTarget? process, IEnumerable<Dictionary<string, object>> items)
        {
            var body = new Dictionary<string, object> { ["items"] = items.ToArray() };
            (string key, object? value) = Utilities.Proc(process);

            if (value != null)
                body[key] = value;

            return body;
        }

        public async Task<List<KernelMapping>> GetKernelMaps(bool includeDirectMap = false)
        {
            var json = await CallAsync("get_kern_maps", Utilities.Query(("dmap", includeDirectMap))).ConfigureAwait(false);

            return Json.List(json, "LIST", m => new KernelMapping
            {
                Name = Json.Str(m, "NAME"),
                Start = Json.Hex(m, "START"),
                End = Json.Hex(m, "END"),
                PhysicalAddress = Json.Hex(m, "PHYSICAL"),
                Protection = (MemoryProtection)Json.UInt(m, "PROT"),
            });
        }

        public Task<T> ReadPhysicalMemory<T>(ulong address, uint? length = null)
            => ReadValue<T>("read_phys_memory", address, length, null);

        public async Task<T> WritePhysicalMemory<T>(ulong address, T value)
        {
            byte[] data = ValueToBytes(value);
            Utilities.CheckHexDataSize(data.Length, nameof(value), "The data to write");

            await PostAsync("write_phys_memory", new Dictionary<string, string>
            {
                ["address"] = Utilities.Hex(address),
                ["data"] = Utilities.ToHex(data),
            }).ConfigureAwait(false);

            return value;
        }

        public async Task<string> DumpKernel(string savePath)
        {
            byte[] data = await CallBytesAsync("dump_kernel",
                Utilities.Query(("download", true)), TimeSpan.FromMinutes(5)).ConfigureAwait(false);

            await Utilities.WriteFileAsync(savePath, data).ConfigureAwait(false);
            return savePath;
        }

        private async Task<T> ReadValue<T>(string endpoint, ulong address, uint? length, ProcessTarget? process)
        {
            EnsureReady();

            byte[] buffer;

            if (typeof(T) == typeof(string))
            {
                buffer = await ReadNullTerminated(endpoint, address, length, process).ConfigureAwait(false);
            }
            else
            {
                buffer = await CallBytesAsync(endpoint,
                    Utilities.Query(Utilities.Proc(process), ("address", Utilities.Hex(address)), ("length", length ?? SizeOfReadType<T>()))).ConfigureAwait(false);

                if (buffer.Length == 0)
                    return default!;
            }

            return (T)ConvertReadBuffer<T>(buffer);
        }

        private static bool IsRequestError(NexusApiException ex) => ex.Code switch
        {
            ApiErrorCode.NotConnected or ApiErrorCode.InvalidCommand or ApiErrorCode.NoOpenApp or
            ApiErrorCode.NotFound or ApiErrorCode.TargetBusy or ApiErrorCode.PS4Only or ApiErrorCode.PS5Only => true,
            _ => false
        };

        private async Task<byte[]> ReadNullTerminated(string endpoint, ulong address, uint? limit, ProcessTarget? process)
        {
            const int ChunkSize = 256;
            const int HardCap = 0x10000;

            int cap = (int)Math.Min(limit ?? HardCap, HardCap);
            var bytes = new List<byte>();
            ulong ptr = address;

            while (bytes.Count < cap)
            {
                int want = Math.Min(ChunkSize, cap - bytes.Count);
                byte[]? block = null;

                while (want >= 1)
                {
                    try
                    {
                        block = await CallBytesAsync(endpoint,
                            Utilities.Query(Utilities.Proc(process), ("address", Utilities.Hex(ptr)), ("length", want))).ConfigureAwait(false);
                    }
                    catch (NexusApiException ex) when (!IsRequestError(ex))
                    {
                        block = null;
                    }

                    if (block != null && block.Length > 0)
                        break;

                    want /= 2;
                }

                if (block == null || block.Length == 0)
                    break;

                int nul = Array.IndexOf(block, (byte)0);

                if (nul >= 0)
                {
                    bytes.AddRange(block.Take(nul));
                    break;
                }

                bytes.AddRange(block);
                ptr += (ulong)block.Length;
            }

            return bytes.ToArray();
        }

        private static uint SizeOfReadType<T>() => typeof(T) switch
        {
            Type t when t == typeof(bool) || t == typeof(byte) || t == typeof(sbyte) || t == typeof(char) => 1,
            Type t when t == typeof(short) || t == typeof(ushort) => 2,
            Type t when t == typeof(int) || t == typeof(uint) || t == typeof(float) => 4,
            Type t when t == typeof(long) || t == typeof(ulong) || t == typeof(double) => 8,
            _ => throw new InvalidOperationException($"Unsupported type {typeof(T)}; pass a length for byte[] reads.")
        };

        private static object ConvertReadBuffer<T>(byte[] buffer) => typeof(T) switch
        {
            Type t when t == typeof(string) => Encoding.UTF8.GetString(buffer),
            Type t when t == typeof(ulong) => BitConverter.ToUInt64(buffer, 0),
            Type t when t == typeof(long) => BitConverter.ToInt64(buffer, 0),
            Type t when t == typeof(uint) => BitConverter.ToUInt32(buffer, 0),
            Type t when t == typeof(int) => BitConverter.ToInt32(buffer, 0),
            Type t when t == typeof(ushort) => BitConverter.ToUInt16(buffer, 0),
            Type t when t == typeof(short) => BitConverter.ToInt16(buffer, 0),
            Type t when t == typeof(byte) => buffer[0],
            Type t when t == typeof(sbyte) => unchecked((sbyte)buffer[0]),
            Type t when t == typeof(byte[]) => buffer,
            Type t when t == typeof(char) => (char)buffer[0],
            Type t when t == typeof(char[]) => Encoding.UTF8.GetChars(buffer),
            Type t when t == typeof(bool) => buffer[0] != 0,
            Type t when t == typeof(float) => BitConverter.ToSingle(buffer, 0),
            Type t when t == typeof(double) => BitConverter.ToDouble(buffer, 0),
            _ => throw new InvalidOperationException($"Unsupported return type {typeof(T)}")
        };

        private static byte[] ValueToBytes<T>(T value) => value switch
        {
            byte[] b => b,
            byte b => new[] { b },
            sbyte sb => new[] { unchecked((byte)sb) },
            char[] c => Encoding.UTF8.GetBytes(c),
            char ch => new[] { (byte)ch },
            string s => Encoding.UTF8.GetBytes(s),
            bool b => new[] { (byte)(b ? 1 : 0) },
            short s => BitConverter.GetBytes(s),
            ushort us => BitConverter.GetBytes(us),
            int i => BitConverter.GetBytes(i),
            uint u => BitConverter.GetBytes(u),
            long l => BitConverter.GetBytes(l),
            ulong ul => BitConverter.GetBytes(ul),
            float f => BitConverter.GetBytes(f),
            double d => BitConverter.GetBytes(d),
            _ => throw new InvalidOperationException($"Unsupported value type: {typeof(T)}")
        };
    }
}
