using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Text;
using System.Text.Json;
using System.Threading.Tasks;
using static NexusFramework.Definitions;

namespace NexusFramework
{
    public partial class Library
    {
        private const uint SymbolTableMagic = 0x584E4600;

        public async Task<LoadedELF?> LoadELF(string path, ProcessTarget? process = null, bool start = true)
        {
            var json = await CallAsync("load_elf",
                Utilities.Query(Utilities.Proc(process), ("path", path), ("start", start)), TimeSpan.FromSeconds(120)).ConfigureAwait(false);

            return new LoadedELF
            {
                Base = Json.Hex(json, "BASE"),
                Entry = Json.Hex(json, "ENTRY"),
                Size = Json.Int(json, "SIZE"),
                Started = Json.Bool(json, "STARTED"),
            };
        }

        public async Task UnloadELF(LoadedELF elf, ProcessTarget? process = null)
        {
            await CallAsync("unload_elf",
                Utilities.Query(Utilities.Proc(process), ("base", Utilities.Hex(elf.Base)), ("size", elf.Size))).ConfigureAwait(false);
        }

        public async Task<LoadedModule?> LoadModuleFromFile(string localPath, ProcessTarget? process = null)
        {
            string remote = "/data/NexusFramework/plugins/" + Path.GetFileName(localPath);
            await UploadFile(localPath, remote).ConfigureAwait(false);
            return await LoadModule(remote, process).ConfigureAwait(false);
        }

        public Task<LoadedModule?> LoadModule(string path, ProcessTarget? process = null)
            => LoadModule(path, (byte[]?)null, process);

        public Task<LoadedModule?> LoadModule(string path, string arguments, ProcessTarget? process = null)
            => LoadModule(path, arguments == null ? null : Encoding.UTF8.GetBytes(arguments + "\0"), process);

        public async Task<LoadedModule?> LoadModule(string path, byte[]? arguments, ProcessTarget? process = null)
        {
            string? argsHex = arguments == null || arguments.Length == 0 ? null : Utilities.ToHex(arguments);

            var json = await CallAsync("load_module",
                Utilities.Query(Utilities.Proc(process), ("path", path), ("args_hex", argsHex)), TimeSpan.FromSeconds(60)).ConfigureAwait(false);

            return new LoadedModule
            {
                Handle = Json.ULong(json, "HANDLE"),
                Module = Json.Str(json, "MODULE"),
                Name = Json.Str(json, "NAME"),
                Base = Json.ULong(json, "BASE"),
                AlreadyLoaded = Json.Bool(json, "ALREADY_LOADED"),
                LoadedByNexus = Json.Bool(json, "LOADED_BY_NEXUS"),
                StartResult = Json.OptionalInt(json, "START_RESULT"),
                PluginLoadResult = Json.OptionalInt(json, "PLUGIN_LOAD_RESULT"),
            };
        }

        public async Task UnloadModule(LoadedModule module, ProcessTarget? process = null, bool force = false)
        {
            await CallAsync("unload_module",
                Utilities.Query(Utilities.Proc(process), ("handle", module.Handle), ("force", force ? (object)1 : null)),
                TimeSpan.FromSeconds(60)).ConfigureAwait(false);
        }

        public Task UnloadModule(ModuleEntry module, ProcessTarget? process = null, bool force = false)
            => UnloadModule(new LoadedModule { Handle = (ulong)module.Handle, Module = module.Name, Name = module.Name }, process, force);

        public Task<UnloadedModule?> UnloadModule(LoadedModule module, string arguments, ProcessTarget? process = null)
            => UnloadModule(module, Encoding.UTF8.GetBytes((arguments ?? string.Empty) + "\0"), process);

        public async Task<UnloadedModule?> UnloadModule(LoadedModule module, byte[] arguments, ProcessTarget? process = null)
        {
            if (arguments == null || arguments.Length == 0)
            {
                await UnloadModule(module, process).ConfigureAwait(false);
                return new UnloadedModule { Handle = module.Handle, Module = module.Module };
            }

            var json = await CallAsync("unload_module",
                Utilities.Query(Utilities.Proc(process), ("handle", module.Handle), ("args_hex", Utilities.ToHex(arguments))),
                TimeSpan.FromSeconds(60)).ConfigureAwait(false);

            if (json.ValueKind != JsonValueKind.Object)
                return null;

            return new UnloadedModule
            {
                Handle = Json.ULong(json, "HANDLE"),
                Module = Json.Str(json, "MODULE", module.Module),
                StopResult = Json.OptionalInt(json, "STOP_RESULT"),
                PluginUnloadResult = Json.OptionalInt(json, "PLUGIN_UNLOAD_RESULT"),
            };
        }

        public async Task<int> GetModuleHandle(string name, ProcessTarget? process = null)
        {
            var response = await CallAsync("get_module_handle",
                Utilities.Query(Utilities.Proc(process), ("name", name))).ConfigureAwait(false);

            return response.ValueKind == JsonValueKind.Number && response.TryGetInt32(out int handle) ? handle : -1;
        }

        public async Task<List<ModuleEntry>> GetModules(ProcessTarget? process = null)
        {
            var json = await CallAsync("get_all_modules", Utilities.Query(Utilities.Proc(process))).ConfigureAwait(false);

            return Json.List(json, "LIST", item => new ModuleEntry
            {
                Handle = Json.Int(item, "HANDLE"),
                Name = Json.Str(item, "NAME"),
                Base = Json.ULong(item, "BASE"),
                Entry = Json.ULong(item, "ENTRY"),
                LoadedByNexus = Json.Bool(item, "LOADED_BY_NEXUS"),
                Path = Json.Str(item, "PATH"),
            });
        }

        public async Task<ulong> ResolveSymbol(int handle, string name, ProcessTarget? process = null)
        {
            var response = await CallAsync("resolve_symbol",
                Utilities.Query(Utilities.Proc(process), ("handle", handle), ("name", name))).ConfigureAwait(false);

            if (response.ValueKind == JsonValueKind.String && Json.TryParseHex(response.GetString(), out ulong address))
                return address;

            throw new InvalidResponseException("'resolve_symbol' did not return an address.");
        }

        public Task<ulong> RemoteCallMethod(ulong address, bool persistent = false, params object?[] args)
            => RemoteCall(null, address, persistent, args);

        public Task<ulong> RemoteCallMethod(ProcessTarget? process, ulong address, bool persistent = false, params object?[] args)
            => RemoteCall(process, address, persistent, args);

        private const int RemoteCallIntegerRegisters = 6;
        private const int RemoteCallVectorRegisters = 8;

        private async Task<ulong> RemoteCall(ProcessTarget? process, ulong address, bool persistent, object?[]? args)
        {
            args ??= Array.Empty<object?>();

            int integers = 0, vectors = 0;
            long copied = 0;

            for (int i = 0; i < args.Length; i++)
            {
                if (args[i] is float || args[i] is double)
                    vectors++;
                else
                    integers++;
            }

            if (integers > RemoteCallIntegerRegisters)
                throw new ArgumentException(
                    $"{integers} integer/pointer arguments given; a remote call passes at most {RemoteCallIntegerRegisters} (rdi, rsi, rdx, rcx, r8, r9).",
                    nameof(args));

            if (vectors > RemoteCallVectorRegisters)
                throw new ArgumentException(
                    $"{vectors} float/double arguments given; a remote call passes at most {RemoteCallVectorRegisters} (xmm0-xmm7).",
                    nameof(args));

            var values = new string?[args.Length];
            var buffers = new byte[]?[args.Length];

            for (int i = 0; i < args.Length; i++)
            {
                object? arg = args[i];

                if (arg == null || arg is byte[] { Length: 0 })
                {
                    values[i] = "0";
                    continue;
                }

                Type type = arg.GetType();

                if (arg is string s)
                    buffers[i] = Encoding.UTF8.GetBytes(s + "\0");
                else if (arg is byte[] bytes)
                    buffers[i] = bytes;
                else if (arg is IntPtr ip)
                    values[i] = Utilities.Hex(unchecked((ulong)ip.ToInt64()));
                else if (arg is UIntPtr up)
                    values[i] = Utilities.Hex(up.ToUInt64());
                else if (!type.IsValueType || type.IsPrimitive || type.IsEnum)
                    values[i] = FormatRegisterArgument(arg);
                else
                {
                    byte[] data;
                    try
                    {
                        data = Utilities.StructureToBytes(arg);
                    }
                    catch (Exception ex) when (ex is ArgumentException || ex is NotSupportedException || ex is MissingMethodException)
                    {
                        throw new ArgumentException($"Argument {i + 1} ({arg.GetType()}) cannot be marshaled.", nameof(args), ex);
                    }

                    if (data.Length <= 8)
                    {
                        ulong packed = 0;
                        for (int b = 0; b < data.Length; b++)
                            packed |= (ulong)data[b] << (b * 8);
                        values[i] = Utilities.Hex(packed);
                    }
                    else
                        buffers[i] = data;
                }

                copied += buffers[i]?.Length ?? 0;
            }

            if (!persistent)
                Utilities.CheckHexDataSize(copied, nameof(args), "The strings and structs passed by pointer");

            var body = new Dictionary<string, string> { ["address"] = Utilities.Hex(address) };
            Utilities.AddProc(body, process);

            for (int i = 0; i < args.Length; i++)
            {
                string slot = (i + 1).ToString(CultureInfo.InvariantCulture);
                byte[]? buffer = buffers[i];

                if (buffer == null)
                    body["arg" + slot] = values[i]!;
                else if (persistent)
                {
                    ulong remote = await AllocateMemory((uint)buffer.Length, MemoryProtection.ReadWrite, process).ConfigureAwait(false);
                    await WriteMemory(remote, buffer, process).ConfigureAwait(false);
                    body["arg" + slot] = Utilities.Hex(remote);
                }
                else
                {
                    body["buf" + slot] = Utilities.ToHex(buffer);
                }
            }

            string text = Utilities.AsText(await PostAsync("rpc_call", body).ConfigureAwait(false)).Trim().Trim('"');

            if (text.StartsWith("0x", StringComparison.OrdinalIgnoreCase))
                return Json.ParseHex(text);

            if (ulong.TryParse(text, NumberStyles.Integer, CultureInfo.InvariantCulture, out ulong value))
                return value;

            throw new InvalidResponseException($"'rpc_call' answered '{text}' instead of a return value.");
        }

        private static string FormatRegisterArgument(object arg)
        {
            switch (arg)
            {
                case bool b:
                    return b ? "true" : "false";
                case char c:
                    return ((int)c).ToString(CultureInfo.InvariantCulture);
                case ulong u:
                    return Utilities.Hex(u);
                case double d:
                    return FormatFloatingPoint(d, d.ToString("R", CultureInfo.InvariantCulture));
                case float f:
                    return FormatFloatingPoint(f, f.ToString("R", CultureInfo.InvariantCulture)) + "f";
                case Enum e:
                    return Enum.GetUnderlyingType(e.GetType()) == typeof(ulong)
                        ? Utilities.Hex(Convert.ToUInt64(e, CultureInfo.InvariantCulture))
                        : Convert.ToInt64(e, CultureInfo.InvariantCulture).ToString(CultureInfo.InvariantCulture);
                case sbyte or byte or short or ushort or int or uint or long:
                    return ((IFormattable)arg).ToString(null, CultureInfo.InvariantCulture);
                default:
                    throw new ArgumentException(
                        $"A {arg.GetType()} cannot be passed to a remote call; pass an integer, float, double, bool, char, enum, IntPtr, string or blittable struct.",
                        "args");
            }
        }

        private static string FormatFloatingPoint(double value, string roundTrip)
        {
            if (double.IsNaN(value))
                return "nan";
            if (double.IsPositiveInfinity(value))
                return "inf";
            if (double.IsNegativeInfinity(value))
                return "-inf";

            string text = roundTrip.ToLowerInvariant();
            return text.IndexOf('.') >= 0 || text.IndexOf('e') >= 0 ? text : text + ".0";
        }

        public async Task<LoadedShellcode> InstallShellcode(string shellcodePath, ProcessTarget? process = null)
        {
            if (!File.Exists(shellcodePath))
                throw new FileNotFoundException("Shellcode binary not found.", shellcodePath);

            Utilities.CheckHexDataSize(new FileInfo(shellcodePath).Length, nameof(shellcodePath), Path.GetFileName(shellcodePath));

            byte[] code = await Utilities.ReadFileAsync(shellcodePath).ConfigureAwait(false);
            if (code.Length == 0)
                throw new InvalidOperationException("Shellcode file is empty.");

            var body = new Dictionary<string, string>
            {
                ["size"] = code.Length.ToString(CultureInfo.InvariantCulture),
                ["data"] = Utilities.ToHex(code),
            };
            Utilities.AddProc(body, process);

            string text = Utilities.AsText(await PostAsync("install_shellcode", body).ConfigureAwait(false)).Trim().Trim('"');

            if (!Json.TryParseHex(text, out ulong entry))
                throw new InvalidResponseException($"'install_shellcode' answered '{text}' instead of an address.");

            return new LoadedShellcode { Entry = entry, Size = code.Length };
        }

        public async Task<bool> RemoveShellcode(LoadedShellcode shellcode, ProcessTarget? process = null)
        {
            if (shellcode == null || shellcode.Entry == ulong.MinValue || shellcode.Size == int.MinValue)
                throw new ArgumentException("Invalid LoadedShellcode: was it returned from InstallShellcode?", nameof(shellcode));

            bool ok = await FreeMemory(shellcode.Entry, (uint)shellcode.Size, process).ConfigureAwait(false);

            if (ok)
            {
                shellcode.Entry = ulong.MinValue;
                shellcode.Size = int.MinValue;
            }

            return ok;
        }

        public async Task<bool> InjectStartDetour<T>(string path, T context) where T : struct
        {
            if (!File.Exists(path))
                throw new FileNotFoundException("Shellcode binary not found.", path);

            Dictionary<string, uint> symbols = ReadSymbolTable(await Utilities.ReadFileAsync(path).ConfigureAwait(false));

            if (!symbols.TryGetValue("_start", out uint entryOffset))
                throw new InvalidDataException("InjectStartDetour: _start symbol not found.");

            LoadedShellcode shellcode = await InstallShellcode(path).ConfigureAwait(false);
            if (shellcode.Entry == 0)
                return false;

            var hooks = typeof(T).GetFields()
                .Select(f => (Field: f, Name: f.GetCustomAttribute<HookAttribute>()?.ExportName))
                .Where(x => x.Name != null)
                .ToList();

            object boxed = context;
            var originals = new Dictionary<string, ulong>();
            var trampolines = new Dictionary<string, ulong>();

            foreach (var (field, name) in hooks)
            {
                originals[name!] = (ulong)field.GetValue(boxed)!;

                ulong page = await AllocateMemory(0x1000, MemoryProtection.All).ConfigureAwait(false);
                trampolines[name!] = page;
                field.SetValue(boxed, page);
            }

            byte[] contextBytes = Utilities.StructureToBytes(boxed);
            ulong remoteContext = await AllocateMemory((uint)contextBytes.Length).ConfigureAwait(false);
            await WriteMemory(remoteContext, contextBytes).ConfigureAwait(false);

            await RemoteCallMethod(shellcode.Entry + entryOffset, true, remoteContext).ConfigureAwait(false);

            foreach (var (_, name) in hooks)
            {
                if (!symbols.TryGetValue(name!, out uint hookOffset))
                {
                    Debug.WriteLine($"[InjectStartDetour] no export for hook {name}");
                    continue;
                }

                await DetourFunction(originals[name!], shellcode.Entry + hookOffset, trampolines[name!]).ConfigureAwait(false);
            }

            return true;
        }

        private static Dictionary<string, uint> ReadSymbolTable(byte[] bin)
        {
            if (bin.Length < 12)
                throw new InvalidDataException("Binary too small to contain a symbol table.");

            uint magic = BitConverter.ToUInt32(bin, bin.Length - 4);
            uint tableStart = BitConverter.ToUInt32(bin, bin.Length - 8);
            uint count = BitConverter.ToUInt32(bin, bin.Length - 12);

            if (magic != SymbolTableMagic)
                throw new InvalidDataException("No symbol table found in the binary.");
            if (count == 0 || count > 4096 || tableStart >= bin.Length)
                throw new InvalidDataException("The symbol table is malformed.");

            var symbols = new Dictionary<string, uint>();
            int pos = (int)tableStart;

            for (uint i = 0; i < count; i++)
            {
                int nameStart = pos;
                while (pos < bin.Length && bin[pos] != 0)
                    pos++;

                if (pos + 1 + 4 > bin.Length)
                    throw new InvalidDataException("The symbol table runs past the end of the binary.");

                string name = Encoding.ASCII.GetString(bin, nameStart, pos - nameStart);
                symbols[name] = BitConverter.ToUInt32(bin, pos + 1);
                pos += 1 + 4;
            }

            return symbols;
        }

        public Task<InstalledHooks> InstallHooks(string blobPath, ProcessTarget? process = null)
        {
            if (!File.Exists(blobPath))
                throw new FileNotFoundException("Hook blob not found.", blobPath);

            return InstallHooks(File.ReadAllBytes(blobPath), process, Path.GetFileName(blobPath));
        }

        public async Task<InstalledHooks> InstallHooks(byte[] blob, ProcessTarget? process = null, string? name = null)
        {
            if (blob == null || blob.Length < 12 || BitConverter.ToUInt32(blob, blob.Length - 4) != SymbolTableMagic)
                throw new ArgumentException("Not a hook blob: there is no NXF symbol table at its end.", nameof(blob));

            Utilities.CheckHexDataSize(blob.Length, nameof(blob), "The hook blob");

            var body = new Dictionary<string, string> { ["data"] = Utilities.ToHex(blob) };
            Utilities.AddProc(body, process);
            if (!string.IsNullOrEmpty(name))
                body["name"] = name!;

            var json = RequireObject(await PostAsync("install_hooks", body, TimeSpan.FromSeconds(60)).ConfigureAwait(false), "install_hooks");

            var installed = new InstalledHooks
            {
                Base = Json.ULong(json, "BASE"),
                Name = name ?? string.Empty,
                Size = Json.ULong(json, "SIZE"),
                Entry = Json.ULong(json, "ENTRY"),
                StartResult = Json.Long(json, "START_RESULT"),
                Hooks = Json.List(json, "HOOKS", h => new InstalledHook
                {
                    Name = Json.Str(h, "NAME"),
                    Original = Json.ULong(h, "ORIGINAL"),
                    Hook = Json.ULong(h, "HOOK"),
                    Trampoline = Json.ULong(h, "TRAMPOLINE"),
                    Error = Json.OptionalStr(h, "ERROR"),
                }),
            };

            foreach (var import in Json.List(json, "IMPORTS", i => i))
                installed.Imports[Json.Str(import, "NAME")] = Json.ULong(import, "ADDRESS");

            return installed;
        }

        public Task<UninstalledHooks> UninstallHooks(InstalledHooks hooks, ProcessTarget? process = null)
            => UninstallHooks(hooks?.Base ?? throw new ArgumentNullException(nameof(hooks)), process);

        public async Task<UninstalledHooks> UninstallHooks(ulong baseAddress, ProcessTarget? process = null)
        {
            var json = RequireObject(await CallAsync("uninstall_hooks",
                Utilities.Query(Utilities.Proc(process), ("base", Utilities.Hex(baseAddress))),
                TimeSpan.FromSeconds(60)).ConfigureAwait(false), "uninstall_hooks");

            return new UninstalledHooks
            {
                Base = Json.ULong(json, "BASE"),
                Name = Json.Str(json, "NAME"),
                StopResult = Json.OptionalLong(json, "STOP_RESULT"),
                Freed = Json.Bool(json, "FREED"),
                Note = Json.OptionalStr(json, "NOTE"),
                Hooks = Json.List(json, "HOOKS", h => new RemovedHook
                {
                    Name = Json.Str(h, "NAME"),
                    Address = Json.ULong(h, "ADDRESS"),
                    Restored = Json.Bool(h, "RESTORED"),
                    Error = Json.OptionalStr(h, "ERROR"),
                }),
            };
        }

        public async Task<ulong> DetourFunction(ulong address, ulong destination, ulong trampoline = 0, ProcessTarget? process = null)
        {
            string text = await CallTextAsync("detour_method",
                Utilities.Query(Utilities.Proc(process), ("address", Utilities.Hex(address)), ("destination", Utilities.Hex(destination)),
                    ("trampoline", trampoline != 0 ? Utilities.Hex(trampoline) : null)),
                TimeSpan.FromSeconds(30)).ConfigureAwait(false);

            if (!Json.TryParseHex(text.Trim().Trim('"'), out ulong placed) || placed == 0)
                throw new InvalidResponseException($"'detour_method' answered '{text}' instead of a trampoline address.");

            return placed;
        }

        public async Task<RemovedDetour> RemoveDetour(ulong address, ProcessTarget? process = null)
        {
            var json = RequireObject(await CallAsync("remove_detour",
                Utilities.Query(Utilities.Proc(process), ("address", Utilities.Hex(address))),
                TimeSpan.FromSeconds(30)).ConfigureAwait(false), "remove_detour");

            return new RemovedDetour
            {
                Address = Json.ULong(json, "ADDRESS"),
                Freed = Json.Bool(json, "FREED"),
                Note = Json.OptionalStr(json, "NOTE"),
            };
        }

        public async Task<HookList> GetHooks(ProcessTarget? process = null, bool allProcesses = false)
        {
            string query = allProcesses ? Utilities.Query(("all", true)) : Utilities.Query(Utilities.Proc(process));
            var json = await CallAsync("list_hooks", query).ConfigureAwait(false);

            return new HookList
            {
                Blobs = Json.List(json, "BLOBS", b => new HookBlobInfo
                {
                    Pid = Json.Int(b, "PID"),
                    Base = Json.ULong(b, "BASE"),
                    Size = Json.ULong(b, "SIZE"),
                    Name = Json.Str(b, "NAME"),
                    HasStop = Json.Bool(b, "HAS_STOP"),
                    Hooks = Json.List(b, "HOOKS", h => new InstalledHook
                    {
                        Name = Json.Str(h, "NAME"),
                        Original = Json.ULong(h, "ADDRESS"),
                        Hook = Json.ULong(h, "HOOK"),
                        Trampoline = Json.ULong(h, "TRAMPOLINE"),
                    }),
                }),
                Detours = Json.List(json, "DETOURS", d => new DetourInfo
                {
                    Pid = Json.Int(d, "PID"),
                    Address = Json.ULong(d, "ADDRESS"),
                    Destination = Json.ULong(d, "DESTINATION"),
                    Trampoline = Json.ULong(d, "TRAMPOLINE"),
                    Size = Json.Int(d, "SIZE"),
                }),
            };
        }
    }
}
