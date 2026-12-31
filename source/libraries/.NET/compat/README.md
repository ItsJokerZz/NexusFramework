# Drop-in libdebug and libframe4

Replacements for the two client DLLs that PS4/PS5 tools use, so that a tool written for ps4debug or
Frame4 talks to NexusFramework instead, without being rebuilt.

| File | Stands in for | Class |
|---|---|---|
| `libdebug.dll` | ps4debug's libdebug 1.3 | `libdebug.PS4DBG` |
| `libframe4.dll` | Frame4's libframe4 0.3.2 | `libframe4.FRAME4` |

## Using one

1. Run the NexusFramework payload on the console, of the same version as `NexusFramework.dll`.
   ps4debug, ps5debug or Frame4 is not needed.
   NexusFramework also [answers their protocols itself](../../../../docs/ps4debug.md), so most tools work
   without any of this.
2. In the tool's folder, replace its `libdebug.dll` or `libframe4.dll` with the one from here.
3. Put `NexusFramework.dll` next to it. Nothing else is needed: the JSON library is inside the wrapper.

It works with tools on .NET Framework 4.7.2 or later (any 4.x tool on an up-to-date Windows 10 or 11)
and on .NET 6 or later.

It cannot work with tools that have no such DLL to replace: ones with the library's source compiled into
the program, or packed into a single file. Tools built against libdebug 1.2 do not run on it either, as
`Connect` and `Disconnect` return a `bool` since 1.3; rebuild those against this DLL.

## What differs from the originals

- `ReadMSR` needs kstuff running on the PS5, and throws without it.
- `SetDebugRegisters` sets them for every thread; they are the same slots as `ChangeWatchpoint`.
- The kernel version texts of `ConsoleInfo` are empty.
- `GetConsoleDebugVersion` answers with the version the DLL stands in for, as tools compare the two.
- libdebug's `ScanProcess` throws past 1,000,000 matches, or addresses for `UnknownInitialValue`. Exact scans compare
  the whole value; the original leaves out the last byte.
- `Call` throws for an argument type it cannot pass; the original passes 0.
- On PS5, `KernelReadMemory` of the kernel's code is refused by the payload, as it would panic the console.

As in the originals, reading memory that is not mapped gives zeros and writing to it does nothing.

## Building

```sh
dotnet build source/libraries/.NET/NexusFramework.slnx -c Release
```

That builds the library and both wrappers into `source/libraries/.NET/bin/Release/netstandard2.0/`.

`Shared/` holds what both have in common; `LIBFRAME4` is defined for libframe4.
