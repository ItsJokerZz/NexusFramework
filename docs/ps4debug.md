# ps4debug, ps5debug and Frame4 tools

NexusFramework answers the network protocols of ps4debug, ps4debug-NG, ps5debug, ps5debug-NG and
Frame4, so tools written for them (PS4 Cheater, Reaper Studio and others) connect without changes.
Point the tool at the console's address as usual.

Handlers: `source/wire/`. The commands run through the same code as the HTTP API, so both can be used
at once.

## Ports

| Port | For |
|---|---|
| 744 TCP | ps4debug and ps5debug, all variants |
| 1010 UDP | Their console search |
| 2811 TCP | Frame4 |
| 2813 UDP | Frame4's console search |
| 755 TCP, on the PC | Debug events: the console connects to the tool, as the originals do. A tool can name another port when it attaches. |
| 3232 and 3321 TCP | The kernel log on the ports those tools read it from, besides 7000 |

## Only one at a time

ps4debug, ps5debug and Frame4 use the same ports. With one of them loaded first, NexusFramework keeps
trying in the background and takes the port over once it is free; everything else in NexusFramework
works meanwhile. To see the state, or to turn the server off:

- webMAN: Settings, "ps4debug tools".
- HTTP: [`/ps4debug_server`](api/connection.md#ps4debug_server).
- .NET: `GetPs4DebugServer()` and `SetPs4DebugServer(enabled)`.

There is no password, exactly as with the originals: anyone on the network can use these ports, as
they can the HTTP API. Keep the console on a network you trust, or turn the server off.

## What differs

- **RDMSR** (ps5debug-NG, Frame4) works on the PS4 through the kernel's own reader, and on the PS5
  while kstuff is running. Without it the command answers with an error.
- **Kernel patches** Frame4 applies on load (address layout, package checks, trap handling) are not
  applied. nexHEN, GoldHEN and etaHEN take care of what homebrew needs.
- **Authentication** in the NG versions is accepted with any answer.
- **Unload** turns this server off until NexusFramework restarts. It does not stop NexusFramework.
- Reading kernel or physical memory is checked as described in [Kernel memory](api/kernel.md), so
  requests that would panic the console are refused.
- Watching memory uses the four hardware watchpoints. Where a firmware has no usable debug registers,
  the [page watches](api/debugger.md#page-watches) take over.
- Without a process, or with one named by a tool, a command acts on exactly the process id the tool
  sends. The home screen is as unprotected here as in the originals.

## Drop-in DLLs

For tools that load `libdebug.dll` or `libframe4.dll`, [replacements](../source/libraries/.NET/compat)
that talk to the HTTP API exist as well. With this server they are no longer needed.
