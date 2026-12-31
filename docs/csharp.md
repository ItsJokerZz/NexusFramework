# NexusFramework for C#

`NexusFramework` is a .NET library (netstandard2.0) for the NexusFramework payload's HTTP API on a PS4 or PS5 (port 2567). It sends the payload, reads console and process information, reads and writes memory, scans, moves files, injects code, places hooks and drives a debugger.

Every snippet below comes from a runnable example in [`source/libraries/.NET/Examples`](../source/libraries/.NET/Examples), a console app that builds against the library. Each section links to its example file.

## Getting started

### Reference the library

No NuGet package is published. Reference the project directly:

```xml
<ItemGroup>
  <ProjectReference Include="..\.NET\NexusFramework.csproj" />
</ItemGroup>
```

The library targets netstandard2.0, so it works with .NET Framework 4.7.2 and later, .NET Core and .NET 5 and later. It depends on `System.Text.Json` 10. The examples target `net10.0`.

The PS4 and PS5 payloads are embedded in the assembly as resources (`payloads/nexus-ps4.elf`, `payloads/nexus-ps5.elf`). `SendPayload` sends them, so an app needs no separate payload file.

> Building the library runs its `BumpBuildNumber` target, which increments `<FileVersion>` in `NexusFramework.csproj`.

### Run the examples

```
cd source/libraries/.NET/Examples
dotnet run -- <console ip> <example> [arguments] [--yes]
dotnet run -- discover
```

Running `dotnet run` with no arguments lists every example and its arguments.

### Connect

```csharp
using NexusFramework;

var api = new Library();

if (!await api.IsRunning("192.168.1.50"))         // never throws
    await api.SendPayload("192.168.1.50");         // needs a payload loader on the console

await api.Connect("192.168.1.50");
try
{
    await api.GetTargetInfo();                      // fills api.Target
    Console.WriteLine($"{api.Target.ConsoleType} {api.Target.Name}, firmware {api.Target.Firmware:F2}");
}
finally
{
    await api.Disconnect(clearTarget: false);
}
```

See [ConnectExample.cs](../source/libraries/.NET/Examples/ConnectExample.cs). Most other examples use a small `IAsyncDisposable` wrapper with the same behavior: [Shared/NexusSession.cs](../source/libraries/.NET/Examples/Shared/NexusSession.cs).

## Key concepts

The snippets in this document assume these `using` directives:

```csharp
using NexusFramework;
using static NexusFramework.Definitions;   // ProcessTarget, MemoryProtection, ScanRange, Registers...
```

### The `Library` instance

- Create one `Library` per console. Commands are async instance methods (`Task` / `Task<T>`).
- Some methods fill properties on the instance and return nothing:
  - `GetTargetInfo()` fills `api.Target`.
  - `GetProcessList()` fills `api.ProcessList`.
  - `GetProcessInfo()` fills `api.Process` (the running app). Pass `memoryMaps: false` to skip reading its memory map, which makes it quicker to call often.
- Other methods return their results.
- `Library` is not `IDisposable`. Call `Disconnect()` when you finish. `Disconnect` also stops the debugger's event listener.
- All instances share one HTTP client, which sends at most 4 requests at a time. The payload serves at most 8 connections at once.
- Console paths are absolute, for example `/data/...`.
- The library returns addresses as `ulong`.

### `Connect` and versions

`Connect(ip)` reads the payload's version into `api.APIVersion` and claims the payload. After that, every command checks that the payload's version equals `api.LibraryVersion`. If the versions differ, the command throws `NexusFrameworkException` ("Library/API mismatch") before it sends anything. To replace the running payload with the one embedded in your library build, call `SendPayload(ip)`. It unloads the running payload first, whatever its version.

If the payload restarts, or another client disconnects it, the payload answers `NotConnected`. The library then claims it again once by itself, after it checks the version again.

### `ProcessTarget`: which process

Every process command takes an optional `ProcessTarget? process` argument, which is the last parameter in most methods:

| Value | Meaning |
| --- | --- |
| `null` (the default) | The running app. On the home screen, this can mean the system UI. |
| `ProcessTarget.Pid(82)` | Process id. An `int` converts implicitly: `ReadMemory<int>(addr, null, 82)`. |
| `ProcessTarget.Exec("eboot.bin")` | Process name. An exact match (case-insensitive) wins; otherwise the first name that starts with the text matches. |
| `ProcessTarget.TitleId("CUSA00018")` | Title id. |
| `ProcessTarget.AppId(0x60000001)` | Application id. |

Because `Exec` also matches a leading fragment, `Exec("Sce")` targets whichever `Sce*` process comes first. The examples avoid this: they resolve the target once against `GetProcessList()`, refuse system processes (`Sce*`, the home screen's title ids in `Definitions.ShellUI_TIDs`, `NPXS*` system apps), and then pass `ProcessTarget.Pid(...)`. The examples that change a process require a named target and never fall back to the running app. See [Shared/Targets.cs](../source/libraries/.NET/Examples/Shared/Targets.cs).

### Exceptions

| Exception | When |
| --- | --- |
| `NexusFrameworkException` | Base class of all the library's exceptions. Also thrown for a library/payload version mismatch. |
| `TargetNotConnectedException` | A command ran before `Connect`. |
| `NexusApiException` | The payload answered with an error. `Code` (`Definitions.ApiErrorCode`) is the kind, `Detail` says why (step, errno), and `Command` is the endpoint. |
| `NexusTimeoutException` | No answer within the request's time budget (`Command`, `Timeout`). |
| `PayloadLoaderNotFoundException` | `SendPayload` found no loader that can take the payload (`Host`). |
| `InvalidResponseException`, `InvalidJsonException` | The reply was not in the shape the command expects. |

Some errors come from outside the library:

- `HttpRequestException`: a network failure (the console is off or unreachable, or the payload stopped). The library does not wrap it.
- `ArgumentException`: arguments the library checks before it sends anything. Examples: more than 6 integer or 8 floating-point remote-call arguments, or more than about 32MB of data in a single write.
- `FileNotFoundException`: a missing local file.

```csharp
try
{
    await api.GetProcessDetails(ProcessTarget.Pid(999_999));
}
catch (NexusApiException ex) when (ex.Code == Definitions.ApiErrorCode.NotFound)
{
    Console.WriteLine($"'{ex.Command}': {ex.Detail}");
}
```

Error codes: `NotConnected`, `InvalidCommand`, `InvalidArguments`, `NoOpenApp` (no process named and no game running), `PS4Only`, `PS5Only`, `TargetBusy`, `NotAttached`, `NotStopped`, `NotFound`, `LimitReached`, `OperationFailed`, `Unknown`. See [ErrorHandlingExample.cs](../source/libraries/.NET/Examples/ErrorHandlingExample.cs) for what to do about each code.

### Timeouts, retries and reconnecting

- **Timeouts.** Each request has its own deadline: 60 s by default, and longer for slow commands (10 minutes for scans and module dumps, 2 minutes for uploads). When the deadline passes, the request throws `NexusTimeoutException`. Public methods take no `CancellationToken` and no timeout argument. To stop waiting sooner, use `Task.WaitAsync`:

  ```csharp
  var stats = await api.GetSystemStats().WaitAsync(TimeSpan.FromSeconds(5), token);   // TimeoutException
  ```

  The request itself still runs to the end on the console.
- **Retries.** When the payload is busy (`TargetBusy`, or HTTP 503 when every worker is taken), the library retries the request a few times with a short delay. Those replies arrive before the payload changes anything, so the retries are safe. The library retries nothing else, because most commands are not idempotent.
- **Reconnecting.** Catch `HttpRequestException` or `NexusTimeoutException`. Poll `IsRunning(ip)` until it returns true, call `Connect(ip)` again, and repeat the command only if it is safe to repeat. See `WithReconnectAsync` in [ErrorHandlingExample.cs](../source/libraries/.NET/Examples/ErrorHandlingExample.cs).

## Payload

[PayloadExample.cs](../source/libraries/.NET/Examples/PayloadExample.cs)

```csharp
try
{
    await api.SendPayload(ip);              // the embedded PS4 or PS5 payload, picked by probing
    // await api.SendPayload(ip, "x.elf");  // or any .elf / .bin on this computer
}
catch (PayloadLoaderNotFoundException ex)
{
    Console.WriteLine($"No loader on {ex.Host}: {ex.Message}");
}
```

`SendPayload` needs a loader listening on the console:

- An ELF loader on port 9021 for ELF files, on either console.
- A BIN loader (such as GoldHEN's) on port 9090 for `.bin` files, on the PS4 only.

With NexusFramework already running, `RunPayload` sends other payloads through it, and `InstallPackage` installs packages:

```csharp
int port = await api.RunPayload("/data/payloads/example.elf");      // a file on the console
port = await api.RunPayload(File.ReadAllBytes("example.elf"));      // or one on this computer

PackageInstall install = await api.InstallPackage("https://example.com/example.pkg");   // or a console path
while ((install = await api.GetInstall(install.Id)).State is InstallState.Installing or InstallState.Paused)
    await Task.Delay(1000);

// while it runs: PauseInstall(id), ResumeInstall(id), CancelInstall(id)
// PS4, to install over a title that is already there: InstallPackage(source, overwrite: true)

await api.UninstallApp("CUSA00001");                     // updateOnly: true removes just the update
```

If a NexusFramework payload is already running, `SendPayload` unloads it first. To stop the payload, call `Unload()` or `Disconnect(unload: true)`.

## System

[SystemExample.cs](../source/libraries/.NET/Examples/SystemExample.cs), [FanExample.cs](../source/libraries/.NET/Examples/FanExample.cs)

```csharp
var stats = await api.GetSystemStats();      // CPU load is measured between calls: the first reads 0
Console.WriteLine($"CPU {stats.CpuTemp}°C, SoC {stats.SocTemp}°C, load {stats.CpuAverage:F1}%");

await api.SendNotification("Hello", subMessage: "second line", icon: NotificationIcons.Trophies);   // button: PS5
List<StorageMount> mounts = await api.GetStorage();
List<ConsoleUser> users = await api.GetUsers();
List<Definitions.InstalledApp> apps = await api.GetAppList(details: false);

FanThreshold fan = await api.GetFanThreshold();   // Current, Default, Min, Max, Read
fan = await api.SetFanThreshold(70);              // clamped; returns the threshold as it now stands
```

The fan threshold is the temperature at which the fan speeds up. A low threshold makes the fan run fast and loud all the time. The valid range is 40–79 on the PS4 (default 79) and 50–95 on the PS5 (default 91).

The control commands do the following:

- `SetPowerState`, `LaunchApplication`, `ExitApplication` and `LaunchURI` control the console.
- `AlarmBuzzer` rings the buzzer.
- `SetFrontLight` shows one of the front light's states, such as `Definitions.FrontLight.Standby`. It changes only the light.
- `ClearWebCache` deletes the console browser's offline page cache.

## Processes

[ProcessesExample.cs](../source/libraries/.NET/Examples/ProcessesExample.cs)

```csharp
await api.GetProcessList();                           // fills api.ProcessList
foreach (var p in api.ProcessList)
    Console.WriteLine($"{p.PID} {p.TitleId} {p.Exec}");

var proc = ProcessTarget.TitleId("CUSA00018");
ProcessDetails details = await api.GetProcessDetails(proc);
List<ThreadInfo> threads = await api.GetProcessThreads(proc);           // no debugger needed
MemoryEntry[]? maps = await api.GetVirtualMemoryMaps(proc);
ModuleBase exe = await api.GetBaseAddress(proc);                        // main executable
ModuleBase libc = await api.GetBaseAddress(proc, "libSceLibcInternal");  // any module, by name or prefix
List<ModuleEntry> modules = await api.GetModules(proc);
```

`FindProcess("eboot.bin")` finds a process by executable name or title id, and `GetProcessName(pid)` gives the name for a PID.

`GetProcessInfo()` reads the running app into `api.Process` (title, version, base address, memory map). `SuspendProcess` and `ResumeProcess` stop and resume every thread of a process. `KillProcess` ends one; it has no default target.

## Memory

[MemoryExample.cs](../source/libraries/.NET/Examples/MemoryExample.cs)

```csharp
int health   = await api.ReadMemory<int>(address, process: proc);      // primitives size themselves
byte[] bytes = await api.ReadMemory<byte[]>(address, 64, proc);        // byte[] / char[] need a length
string name  = await api.ReadMemory<string>(address, process: proc);   // up to the NUL (max 64KB)
byte[] some  = await api.ReadMemoryPartial(address, 0x8000, proc);     // unreadable pages read as zeros

await api.WriteMemory(address, 100, proc);                 // int, float, double, bool, byte[], string (no NUL added)
ulong final = await api.ResolvePointerChain(baseAddress, [0x10, 0x28], proc);   // last offset added without a read

ulong buffer = await api.AllocateMemory(0x4000, Definitions.MemoryProtection.ReadWrite, proc);
await api.SetMemoryProtection(buffer, 0x4000, Definitions.MemoryProtection.Read, proc);
List<MemoryAllocation> live = await api.GetAllocations(proc);
await api.FreeMemory(buffer, 0x4000, proc);
```

Many small reads or writes are much faster in one request:

```csharp
byte[]?[] values = await api.ReadMemoryBatch([new MemoryRange(health, 4), new MemoryRange(ammo, 4)], proc);   // null = not mapped
Dictionary<int, string> failed = await api.WriteMemoryBatch([new MemoryWrite(health, new byte[] { 100, 0, 0, 0 })], proc);
```

How reads and writes behave:

- Breakpoints set by the debugger are hidden from `ReadMemory`, which returns the original bytes.
- `WriteMemory` also writes to read-only and execute-only pages, because the payload lifts the protection and retries. That is how code patches work.
- One write carries a little under 32MB, because the data travels as hex.

`ReadMemory<T>` and `WriteMemory` take primitives, `byte[]`, `char[]` and strings. To read or write a struct, move its bytes and convert them with `MemoryMarshal`:

```csharp
byte[] raw = await api.ReadMemory<byte[]>(address, (uint)Marshal.SizeOf<PlayerState>(), proc);
PlayerState player = MemoryMarshal.Read<PlayerState>(raw);
```

The kernel has its own commands:

- `ReadKernelMemory<T>` and `WriteKernelMemory` read and write kernel memory. On the PS5, the payload refuses access to execute-only kernel text.
- `FindKernelMemory(pattern)` searches kernel data, and `ReadMSR(register)` reads a processor register.
- `GetKernelLayout()` returns where the kernel's code, data and direct map are and whether the code can be read (`CodeOpen`), and `GetKernelMaps()` every range it has mapped.
- `ReadPhysicalMemory<T>` and `WritePhysicalMemory` work on physical addresses, and only on RAM.
- `DumpModule(savePath, module, proc)` saves a module as an ELF that IDA or Ghidra can open.

## Scanning

[ScanExample.cs](../source/libraries/.NET/Examples/ScanExample.cs)

```csharp
// Array of bytes: "48 8B 05 ?? ?? ?? ??", nibble wildcards "48 8B ? ? 4?", or packed hex.
AobScanResult aob = await api.AobScan("48 8B 05 ?? ?? ?? ??",
    new Definitions.ScanRange { Module = "eboot.bin" }, maxResults: 100, process: proc);
ulong first = await api.AobScanFirst("55 48 89 E5", "eboot.bin", proc);
ulong[][] many = await api.AobScanMany(["48 8B 05 ?? ?? ?? ??", "55 48 89 E5"], process: proc);   // one pass for all

// Who calls, jumps to, or reads, writes or points at an address.
List<CrossReference> refs = await api.FindReferences(first, includePointers: true, process: proc);

// Value scan: the results stay on the console between passes.
ScanStatus status = await api.FirstScan(100, Definitions.ScanCompare.Exact, process: proc);
status = await api.NextScan(Definitions.ScanCompare.Exact, 95);       // typed
status = await api.NextScan(Definitions.ScanCompare.Decreased);       // relative to the last pass
List<ScanResult> results = await api.GetScanResults(0, 50, live: true);
await api.ClearScan();
```

The scan commands work as follows:

- A first scan supports `Exact`, `NotEqual`, `Bigger`, `Smaller`, `Between` and `Unknown`. `Unknown` copies the memory, past 256MB to a file on the console; a `ScanRange` makes it much faster.
- Later passes also support `Increased`, `Decreased`, `Changed`, `Unchanged`, `IncreasedBy` and `DecreasedBy`.
- The untyped `FirstScan(ScanValueType, ScanCompare, string value, ...)` overload handles `Bytes` (an AOB pattern) and `String` (`utf16` for wide strings).
- `ScanResult.PreviousValue` is the value before the last pass. `plainNumbersOnly` leaves out floats no game would use.
- `CancelScan()` stops a pass from another task; the pass returns what it found, with `Cancelled` set.
- The console holds one scan at a time. If a scan is already running, a new one fails with `TargetBusy`.

## Files

[FilesExample.cs](../source/libraries/.NET/Examples/FilesExample.cs)

```csharp
List<Definitions.FileEntry> entries = await api.ListDirectory("/data");   // folders first
await api.UploadFile(@"C:\temp\hello.txt", "/data/demo/hello.txt");      // up to 64MB; makes folders
byte[] data = await api.ReadFile("/data/demo/hello.txt", offset: 0, length: 5);
await api.DownloadFile("/data/demo/hello.txt", @"C:\temp\copy.txt");
await api.RenamePath("/data/demo/hello.txt", "/data/demo/renamed.txt");
await api.MakeDirectory("/data/demo/sub");
await api.CopyPath("/mnt/usb0/mods", "/data/mods",                        // folders too; waits for the end
    new Progress<Definitions.FileCopy>(c => Console.WriteLine($"{c.Done} of {c.Total}")));
Definitions.FileChecksums sums = await api.GetChecksums("/data/mods.zip");  // CRC32, MD5, SHA-256
await api.ExtractZip("/data/mods.zip", "/data/mods", overwrite: true);
await api.FetchUrl("http://192.168.1.10/mods.zip", "/data/mods.zip");     // the console downloads it itself
var (packages, complete) = await api.FindFiles("*.pkg", "/data");         // complete: false when it stopped early
Definitions.PathSize size = await api.GetPathSize("/data/mods");
await api.SetPermissions("/data/mods", "0777", recursive: true);
ulong deleted = await api.DeletePath("/data/demo");                       // recursive
```

`StartChecksum`, `StartExtract`, `StartFetch` and `StartCopy` return at once with the job; `GetCopy(id)` follows it, `CancelCopy(id)` stops it and `FinishJob(job)` waits for it. Two jobs run at a time. `FetchUrl` does not check `https://` certificates.

The payload refuses to delete top-level folders and the user partition's own folders.

## Injection

`LoadELF(path, proc, start: false)` maps an ELF without starting it.

[InjectionExample.cs](../source/libraries/.NET/Examples/InjectionExample.cs)

```csharp
int libc = await api.GetModuleHandle("libSceLibcInternal.sprx", proc);   // -1 when not loaded
ulong strlen = await api.ResolveSymbol(libc, "strlen", proc);            // by name or NID

ulong n = await api.RemoteCallMethod(proc, strlen, false, "Hello");      // returns RAX
await api.RemoteCallMethod(proc, memcpy, false, buffer, new byte[] { 1, 2, 3, 4 }, 4);
await api.RemoteCallMethod(proc, snprintf, false, buffer, 64, "%.4f", Math.PI);
```

`RemoteCallMethod(process, address, persistent, params args)` places arguments according to the SysV ABI:

- Integers, bools, enums, pointers (`ulong`, `IntPtr`), strings, `byte[]` and structs go in `rdi`–`r9`, at most 6.
- `float` and `double` values go in `xmm0`–`xmm7`, at most 8. `al` holds their count, as variadic functions expect.
- A string is passed as a pointer to a NUL-terminated UTF-8 copy.
- A `byte[]` is passed as a pointer to a copy of its bytes.
- A struct of 8 bytes or less is passed by value. A larger struct is passed as a pointer to a copy.

The copies are freed after the call unless `persistent` is true. Only RAX comes back. If the function crashes, does not return, or the process exits, the call throws `NexusApiException` (`OperationFailed`).

The other injection commands:

```csharp
LoadedModule? mod = await api.LoadModuleFromFile(@"C:\plugins\x.sprx", proc);   // uploads, then loads
LoadedModule? mod2 = await api.LoadModule("/data/x.sprx", proc);                // already on the console
await api.UnloadModule(mod!, proc);                                             // only modules Nexus loaded, unless force

LoadedELF? elf = await api.LoadELF("/data/x.elf", proc);                        // map, link, start

LoadedShellcode code = await api.InstallShellcode("code.bin", proc);            // executable memory
ulong rax = await api.RemoteCallMethod(proc, code.Entry);
await api.RemoveShellcode(code, proc);

ulong trampoline = await api.DetourFunction(functionAddress, hookAddress, process: proc);   // call trampoline to pass through
await api.RemoveDetour(functionAddress, proc);
```

## Hooks

[HooksExample.cs](../source/libraries/.NET/Examples/HooksExample.cs)

A hook blob is position-independent code with an `NXF` symbol table at the end. Build one from [`source/test_hook`](../source/test_hook) with `make` in WSL; it produces `shell.bin`. See [Writing a blob](api/hooks.md#writing-a-blob) for the `NX_IMPORT`, `NX_HOOK`, `NX_START` and `NX_STOP` macros.

`NX_HOOK` addresses belong to one build of one game, so install a blob only into the game it was written for.

```csharp
InstalledHooks installed = await api.InstallHooks("shell.bin", proc);   // links imports, runs _start, places hooks
foreach (var hook in installed.Hooks)
    Console.WriteLine(hook.Placed ? $"{hook.Name} -> 0x{hook.Trampoline:X}" : $"{hook.Name}: {hook.Error}");

HookList placed = await api.GetHooks(proc);                 // or GetHooks(allProcesses: true)

UninstalledHooks removed = await api.UninstallHooks(installed, proc);   // _stop, unhook, free
if (!removed.Freed)
    Console.WriteLine(removed.Note);                        // a thread is still inside: call again later
```

## Debugger

[DebuggerExample.cs](../source/libraries/.NET/Examples/DebuggerExample.cs)

Always attach first and name the process. If no debugger session exists, every debugger command attaches to the running app by itself.

```csharp
api.BreakpointHit += (_, e) => Console.WriteLine($"hit {e}");   // raised on a thread-pool thread
api.WatchpointHit += (_, e) => Console.WriteLine($"watch {e}");
api.ProcessException += (_, e) => Console.WriteLine($"fault at 0x{e.FaultAddress:X}");

DebuggerStatus status = await api.AttachDebugger(proc, stop: false, listen: true);
try
{
    await api.StopProcess();                                  // break all
    Registers regs = await api.GetRegisters();                // the stop thread's, by default
    List<ulong> stack = await api.GetCallStack(max: 8);
    List<Instruction> code = await api.DecodeInstructions(regs.RIP, 4, proc);
    Console.WriteLine(code[0].Text);                          // "mov rax, qword ptr [rdi+0x10]"
    AssembledCode patch = await api.WriteAssembly(address, "xor eax, eax\nret", proc);   // Assemble() only returns the bytes
    List<CallFrame> frames = await api.GetCallFrames();       // the call stack with its stack contents and code
    DebugEvent step = await api.Step(count: 1);
    await api.SetRegister("RAX", 0);
    await api.SetFloatRegister("XMM0", 1.0f);                 // also SetDebugRegisters and SetSegmentBases
    await api.ContinueProcess();                              // ContinueProcess(0) swallows a fault signal

    Breakpoint bp = await api.SetBreakpoint(address, Definitions.BreakpointMode.Trace);   // Break / Trace / Once
    await api.RemoveBreakpoint(bp.Id);

    // Stops only when the expression is true, and only after 10 such hits.
    bp = await api.SetBreakpoint(address, condition: "RDI == 5 && dword[RSI+8] > 100", skip: 10);

    ProcessDump dump = await api.DumpProcess();               // a core file on the console, and a text report
    await api.SetCrashDumps(true);                            // the same on every crash; see DebugEvent.DumpPath

    // "Find what writes": a Trace write watchpoint for 10 seconds.
    Dictionary<ulong, int> writers = await api.FindWhatWrites(dataAddress, 4, TimeSpan.FromSeconds(10));
}
finally
{
    await api.DetachDebugger();       // lifts breakpoints and watchpoints, resumes, stops the listener
}
```

There are four watchpoint slots: `SetWatchpoint(address, length, type, mode, index, method)`, `ClearWatchpoint`, `GetWatchpoints`. With `WatchpointMethod.Hardware` the length is 1, 2, 4 or 8, and the address must be aligned to it; `Page` covers 1 to 65536 bytes anywhere, with [some limits](api/debugger.md#page-watches). `Auto`, the default, picks for you.

To poll for events instead of handling the .NET events, call `GetDebugEvents(after, waitMs)`. `StepOver` and `StepOut` return the `STEP` event. When its `Reason` is `RUNNING`, the call is taking longer than a second, and the event arrives when it ends. The condition syntax is in [Breakpoints and watchpoints](api/debugger.md#breakpoints-and-watchpoints).

## Cheats

[CheatsExample.cs](../source/libraries/.NET/Examples/CheatsExample.cs)

```csharp
CheatFile cheats = Library.ParseCheatFile("game.json", File.ReadAllText("game.json"));   // .json or .shn; offline
foreach (var mod in cheats.Mods)
    Console.WriteLine($"{mod.Name}: {await api.GetCheatState(mod, proc)}");   // On / Off / Mismatch

await api.SetCheat(cheats.Mods[0], enable: true, proc);
```

`Mismatch` means the bytes in memory are neither the cheat's "on" bytes nor its "off" bytes, most likely because the game is a different version. Leave such cheats alone.

## Discovery

[DiscoveryExample.cs](../source/libraries/.NET/Examples/DiscoveryExample.cs)

```csharp
// The consoles' own discovery broadcast (PS4 on UDP 987, PS5 on 9302), on every ethernet/Wi-Fi adapter.
List<Definitions.DiscoveredConsole> consoles = await Library.DiscoverConsoles(waitMs: 1500, checkNexus: true);

// For networks that block broadcasts: tries TCP 2567 on every address of each local subnet (up to a /22).
List<string> running = await Library.SweepForNexus();

// One console by address: its details, or null when NexusFramework is not running there.
Definitions.DiscoveredConsole? console = await Library.GetConsole("192.168.1.50");
```

These methods are static, so they need no `Library` instance and no connection. For consoles running NexusFramework, `DiscoveredConsole` also holds the payload version, firmware, model, running app and temperatures.

`ConsoleBook` remembers consoles between runs, in `%LOCALAPPDATA%\NexusFramework\consoles.json` unless given another path:

```csharp
var book = new ConsoleBook();
foreach (var c in consoles)
    book.Save(c);

SavedConsole? saved = book.Find("Living room");   // by name, address or id
book.Remove("192.168.1.50");
```

## Kernel log

```csharp
using var stop = new CancellationTokenSource(TimeSpan.FromMinutes(1));
await Library.ReadKernelLog("192.168.1.50", line => Console.WriteLine(line), stop.Token);
```

It returns when the token is cancelled or the console closes the stream.
