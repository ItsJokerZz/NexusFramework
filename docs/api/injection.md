# Code injection

Running code inside a process: ELF images, `.sprx` modules, symbol lookup,
remote function calls, raw shellcode and function detours. Hook blobs
(`/install_hooks`, `/uninstall_hooks`, `/list_hooks`) are documented in
[hooks.md](hooks.md).

Handlers: `source/commands/injection.cpp`. Routes: `source/http/router.cpp`.

> **Danger.** Everything on this page writes to, or runs code in, another
> process. A wrong address, a wrong prototype or a bad module crashes the
> target. Never aim these routes at system processes (`SceShellUI`,
> `SceShellCore`, ...) unless you know exactly what you are doing: stopping or
> crashing them freezes or reboots the console. With no selector and no game
> running, "the running app" is `SceShellUI` (see below), so always pass a
> selector when no game is up.

## Conventions on this page

- Every route accepts `GET` or `POST` (`HEAD` is treated as `GET`). Parameters
  come from the query string, a form body or a JSON body (query first).
- Every JSON answer is `{"RESPONSE": <data>}`. Failures are also HTTP 200:
  `{"RESPONSE": {"ERROR": <code>, "MESSAGE": "...", "DETAIL": "..."}}`.
  `DETAIL` is present when the handler gave one.
- **Connect**: none of these routes is `OPEN`, so a library caller (one that
  sends the `X-Nexus-Library` header or `library=1`) must have called
  [`/connect`](connection.md#connect) first, or it gets `NOT_CONNECTED` (1).
  Raw callers (curl, a browser) are never gated.
- **Target lock**: the route has the router's `TARGET` flag. It runs only while
  it holds the daemon-wide target lock shared by every ptrace-driving command.
  It waits up to 10 seconds for the lock, then answers `TARGET_BUSY` (7).
- **Process selector**: the route acts on the process chosen by `pid=`,
  `exec=`, `tid=` or `aid=` (checked in that order), see
  [Process selection](processes.md#process-selection). With none of them it is
  the running app; when no game is running that resolves to `SceShellUI`.
  A selector that matches nothing answers `NOT_FOUND` (10); no selector and no
  app at all answers `NO_OPEN_APP` (4).

### Number formats

Each parameter table names one of these formats. All of them are strict:
anything but the number itself is refused.

| Format | Accepts | Malformed value |
|---|---|---|
| `u64` | Decimal, or hex with `0x`. A leading `0` is decimal (`010` = 10). No sign. | `INVALID_ARGS` (3) naming the parameter. |
| `stoul` | As `u64`, or hex digits with `0x` optional where the table says hex. | `INVALID_ARGS` (3) naming the parameter. |
| `hex` | Hex digits, `0x` optional, spaces ignored, even digit count, non-empty. | Route-specific `INVALID_ARGS`. |
| `bool` | `1`, `true`, `yes`, `on` (any case) are true; any other non-empty value is false. | - |

Addresses in responses are `"0x..."` strings with upper-case digits, except
`/rpc_call`, which answers with lower-case digits.

### Routes

| Route | Connect | Target lock | Process selector | Platforms |
|---|---|---|---|---|
| [`/load_elf`](#load_elf) | Yes | Yes | Yes | PS4, PS5 |
| [`/unload_elf`](#unload_elf) | Yes | Yes | Yes | PS4, PS5 |
| [`/load_module`](#load_module) | Yes | Yes | Yes | PS4, PS5 |
| [`/unload_module`](#unload_module) | Yes | Yes | Yes | PS4, PS5 |
| [`/get_module_handle`](#get_module_handle) | Yes | Yes | Yes | PS4, PS5 |
| [`/get_all_modules`](#get_all_modules) | Yes | Yes | Yes | PS4, PS5 |
| [`/resolve_symbol`](#resolve_symbol) | Yes | No | Yes | PS4, PS5 |
| [`/rpc_call`](#rpc_call) | Yes | Yes | Yes | PS4, PS5 |
| [`/install_shellcode`](#install_shellcode) | Yes | Yes | Yes | PS4, PS5 |
| [`/detour_method`](#detour_method) | Yes | Yes | Yes | PS4, PS5 |
| [`/remove_detour`](#remove_detour) | Yes | Yes | Yes | PS4, PS5 |

### Interaction with the debugger

When the [debugger](debugger.md) is attached to the target:

- `/load_elf`, `/unload_elf`, `/load_module` and `/unload_module` let go of the
  debugger's trace for the duration (NineS attaches on its own) and take it
  back afterwards, re-arming breakpoints and watchpoints. See
  [debugger.md](debugger.md#other-commands-and-the-debugger).
- `/rpc_call`, `/install_shellcode`, `/detour_method` and `/remove_detour`
  borrow the debugger's trace: the process is stopped if it was running, every
  breakpoint and watchpoint is lifted for the duration, then put back, and the
  process resumed if it had been running.

### Persistence

Modules loaded by `/load_module` are recorded in
`/data/NexusFramework/modules.json`; detours (and hook blobs) in
`/data/NexusFramework/hooks.json`. Both survive a payload restart, so
`/unload_module` and `/remove_detour` still work after one. Each record
carries the pid and the kernel's `struct proc` address, so a record is dropped
as soon as its process is gone, and a later process that reuses the pid never
matches it. ELF images from `/load_elf` are remembered in memory only.

---

## `/load_elf`

Maps an ELF file from the console into the target, relocates it and starts its
entry point, using NineS. With `start=0` it is only mapped.

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `path` | string | required | Path of the ELF on the console, e.g. `/data/my.elf`. It must be a valid ELF that NineS can map. |
| `start` | `bool` | true | Start the entry point. `start=0` maps and relocates the image and leaves starting it to you, for example with [`/rpc_call`](#rpc_call) on `ENTRY`. |
| `pid`, `exec`, `tid`, `aid` | selector | running app | Target process. |

**Behavior:**

- NineS is called with its jailbreak option on: the target's credentials are
  elevated while the entry point is started (on its own thread) and restored
  about a second later.
- The image is remembered (in memory, keyed by pid and `struct proc`) so
  `/unload_elf` can also remove NineS's support pages and call the image's
  `nines_stop` export.

**Response:**

| Key | Type | Meaning |
|---|---|---|
| `BASE` | string | Lowest loaded address of the image. |
| `ENTRY` | string | Address of the entry point. |
| `SIZE` | integer | Size of the mapped image in bytes (pass to `/unload_elf`). |
| `STARTED` | bool | The entry point was started. |

```json
{"RESPONSE": {"BASE": "0x91B4C000", "ENTRY": "0x91B4C3A0", "SIZE": 49152, "STARTED": true}}
```

**Errors:**

| Code | When |
|---|---|
| `INVALID_ARGS` (3) | `path=` missing (no `DETAIL`). |
| `UNKNOWN_ERROR` (0) | The file cannot be read or is not a valid ELF, or the injection failed (no `DETAIL`; see the payload log). |
| `NOT_FOUND` (10), `NO_OPEN_APP` (4) | Selector errors. |
| `TARGET_BUSY` (7) | Target lock not obtained within 10 s. |

```sh
curl "http://192.168.1.50:2567/load_elf?pid=97&path=/data/my_mod.elf"
```

---

## `/unload_elf`

Removes an ELF image. For an image `/load_elf` loaded in this payload run, the
recorded details are used: its `nines_stop` export (if it has one) is called
first, then the image and NineS's support pages are unmapped. For
anything else (including images loaded before a payload restart), only
`base`..`base+size` is unmapped.

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `base` | `stoul` base 16 | required | `BASE` from `/load_elf`. `0x` optional. |
| `size` | `stoul` base 0 | required | Bytes to unmap when the image is not recorded (`SIZE` from `/load_elf`). Ignored for a recorded image. |
| `pid`, `exec`, `tid`, `aid` | selector | running app | Target process. |

**Response:**

```json
{"RESPONSE": "Action completed successfully."}
```

**Errors:**

| Code | When |
|---|---|
| `INVALID_ARGS` (3) | `base=` or `size=` missing (no `DETAIL`), or not a number (`DETAIL` is the C++ exception text). |
| `UNKNOWN_ERROR` (0) | NineS could not unload it: `nines_stop` did not finish (NineS's default 5 s limit; the image is left mapped), the attach failed, or an unmap failed. |
| `NOT_FOUND` (10), `NO_OPEN_APP` (4), `TARGET_BUSY` (7) | As above. |

**Notes:**

- The record is forgotten before the unload is attempted, so after a failure a
  retry unmaps only `base`..`base+size`.
- Unmapping code that a thread is still running crashes the process. Make sure
  the ELF's threads have finished (that is what `nines_stop` is for).

```sh
curl "http://192.168.1.50:2567/unload_elf?pid=97&base=0x91B4C000&size=49152"
```

---

## `/load_module`

Loads a `.sprx`/`.prx` module into the target with
`sceKernelLoadStartModule`, the way nexHEN loads plugins, optionally passing
arguments to its `module_start`.

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `path` (or `module`, `file`) | string | required | The module on the console. `/data/...` and `/user/data/...` are both rewritten to `/data/...`, the path a game's sandbox sees. |
| `args` | string | none | Text passed to `module_start`, with its terminating NUL. |
| `args_hex` | `hex` | none | Raw bytes passed to `module_start`. Takes precedence over `args`. |
| `pid`, `exec`, `tid`, `aid` | selector | running app | Target process. |

**Behavior:**

- Without arguments: NineS's `load_plugin` (`module_start` gets none).
- With arguments (at most 4096 bytes): `sceKernelLoadStartModule(path, size,
  args, 0, NULL, &result)` runs on a new thread in the process, so
  `module_start(size_t size, const void *args)` receives them and its return
  value comes back as `START_RESULT`. If the module exports `plugin_load`, it
  is then called with `(size, copy of args)`.
- The whole load has a 14 s limit.
- Arguments with a module that is already loaded are refused: `module_start`
  would not run again.
- A module this call loads is recorded as loaded by Nexus (persisted, see
  [Persistence](#persistence)); only those can be unloaded without `force=1`.

**Response:**

| Key | Type | Meaning |
|---|---|---|
| `HANDLE` | integer | Module handle. |
| `NAME` | string | Module name (the file name). |
| `MODULE` | string | The path as given. |
| `LOADED_AS` | string | The path passed to the loader (after the `/data` rewrite). |
| `LOADED_BY_NEXUS` | bool | True when Nexus loaded it (now or earlier). False when it was already loaded by something else. |
| `BASE` | string | Load address, when known. |
| `ALREADY_LOADED` | bool | Present (true) when the module was already loaded before this call. |
| `ARGS_SIZE` | integer | Present when arguments were passed: their size in bytes. |
| `START_RESULT` | integer | Present when arguments were passed and `module_start` ran: its return value. |
| `PLUGIN_LOAD_RESULT` | integer | Present when a `plugin_load` export ran: its return value. |

```json
{"RESPONSE": {"HANDLE": 52, "NAME": "my_plugin.sprx", "MODULE": "/data/plugins/my_plugin.sprx", "LOADED_AS": "/data/plugins/my_plugin.sprx", "LOADED_BY_NEXUS": true, "BASE": "0x8A4E8000", "ARGS_SIZE": 6, "START_RESULT": 0}}
```

**Errors:**

| Code | When |
|---|---|
| `INVALID_ARGS` (3) | `path= is required`; `args_hex= is not whole hex bytes`; `module arguments are limited to 4KB`. |
| `OPERATION_FAILED` (12) | `DETAIL` says why: `already loaded, so its module_start will not run again - unload it first to pass arguments`; `the process has no module loader to call`; `could not start the loader thread in the process`; `the load timed out`; `the process refused the module (0x8002xxxx)`; `0x80020008: the file is a plain ELF, not a signed SPRX - use the original plugin file`; `loaded, but no module by that name appeared`. |
| `NOT_FOUND` (10), `NO_OPEN_APP` (4), `TARGET_BUSY` (7) | As above. |

**Notes:** The file must be a signed SELF/SPRX; a plain ELF is rejected by the
system loader. Use [`/upload_file`](files.md#upload_file) to put the module on
the console first.

```sh
curl "http://192.168.1.50:2567/load_module?pid=97&path=/data/plugins/my_plugin.sprx&args=hello"
```

---

## `/unload_module`

Unloads a module that `/load_module` loaded. Modules the game or the system
loaded are refused unless `force=1`: they are still in use, and pulling them
out crashes the game.

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `path` (or `module`, `file`) | string | one of these or `handle` | Module to unload; only its file name is used for the lookup. |
| `handle` | `stoul` base 0 | one of these or `path` | Module handle (takes precedence over `path`). |
| `force` | exact `1` | off | Unload a module Nexus did not load. Only the literal value `1` counts (not `true`). |
| `args` | string | none | Text passed to `module_stop`, with its NUL. |
| `args_hex` | `hex` | none | Raw bytes passed to `module_stop`. Takes precedence over `args`. At most 4096 bytes. |
| `pid`, `exec`, `tid`, `aid` | selector | running app | Target process. |

**Behavior:**

- Without arguments: NineS's `unload_plugin` by module name.
- With arguments: a `plugin_unload` export (if any) runs first, then
  `sceKernelStopUnloadModule(handle, size, args, 0, NULL, &result)`, so
  `module_stop(size, args)` gets them. 14 s limit.
- On success the Nexus record is dropped.

**Response:** without arguments, the success string:

```json
{"RESPONSE": "Action completed successfully."}
```

With arguments, an object:

| Key | Type | Meaning |
|---|---|---|
| `MODULE` | string | Module name. |
| `HANDLE` | integer | Module handle. |
| `ARGS_SIZE` | integer | Size of the arguments. |
| `STOP_RESULT` | integer | `module_stop`'s return value. |
| `PLUGIN_UNLOAD_RESULT` | integer | Present when a `plugin_unload` export ran: its return value. |

```json
{"RESPONSE": {"MODULE": "my_plugin.sprx", "HANDLE": 52, "ARGS_SIZE": 5, "STOP_RESULT": 0}}
```

**Errors:**

| Code | When |
|---|---|
| `INVALID_ARGS` (3) | Neither `path` nor `handle` (no `DETAIL`); bad `handle` (C++ exception text); argument errors as in `/load_module`. |
| `NOT_FOUND` (10) | `no module by that name or handle is loaded`. |
| `OPERATION_FAILED` (12) | `<name> was not loaded by Nexus - the game or the system loaded it and still uses it`; with arguments: `the process refused to unload it (0x...)`, loader errors as in `/load_module`, `unloaded, but module_stop's result could not be read back`, or `unloaded, but the process stopped (crashing)/exited right after - a thread of the module was probably still running in its code`. |
| `UNKNOWN_ERROR` (0) | Without arguments: NineS's unload failed (no `DETAIL`). |
| `NO_OPEN_APP` (4), `TARGET_BUSY` (7) | As above. |

**Notes:** A module whose threads are still running when its code is unmapped
takes the process down. Stop them in `module_stop`.

```sh
curl "http://192.168.1.50:2567/unload_module?pid=97&path=my_plugin.sprx"
```

---

## `/get_module_handle`

Looks up a loaded module's handle by name.

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `name` | string | required | Module name, e.g. `libSceNet.sprx`. |
| `pid`, `exec`, `tid`, `aid` | selector | running app | Target process. |

**Response:** an integer: the handle, or `-1` when no such module is loaded
(this is not an error response).

```json
{"RESPONSE": 34}
```

**Errors:** `INVALID_ARGS` (3) when `name=` is missing (no `DETAIL`); selector
errors; `TARGET_BUSY` (7).

```sh
curl "http://192.168.1.50:2567/get_module_handle?pid=97&name=libSceNet.sprx"
```

---

## `/get_all_modules`

Lists the modules loaded in the target.

**Parameters:** `pid`, `exec`, `tid`, `aid` (selector).

**Response:**

| Key | Type | Meaning |
|---|---|---|
| `COUNT` | integer | Number of modules. |
| `LIST` | array | One object per module, below. |

| Module key | Type | Meaning |
|---|---|---|
| `HANDLE` | integer | Handle (0 is the game's executable). |
| `NAME` | string | Module name. |
| `BASE` | string | Load address; omitted when 0. |
| `ENTRY` | string | Entry point; omitted when 0. |
| `LOADED_BY_NEXUS` | bool | Present (true) only for modules `/load_module` loaded. |
| `PATH` | string | Present with `LOADED_BY_NEXUS`: the path it was loaded from. |

```json
{"RESPONSE": {"COUNT": 2, "LIST": [{"HANDLE": 0, "NAME": "eboot.bin", "BASE": "0x400000", "ENTRY": "0x401000"}, {"HANDLE": 52, "NAME": "my_plugin.sprx", "BASE": "0x8A4E8000", "LOADED_BY_NEXUS": true, "PATH": "/data/plugins/my_plugin.sprx"}]}}
```

**Errors:** selector errors; `TARGET_BUSY` (7). A list that cannot be read
comes back empty, not as an error.

**Notes:** Side effect: Nexus records for modules that are no longer in the
list (unloaded some other way) are dropped.

```sh
curl "http://192.168.1.50:2567/get_all_modules?pid=97"
```

---

## `/resolve_symbol`

Finds a function's address in the target.

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `name` | string | required | Symbol name, or a NID. A NID contains `+`, which the API keeps literal. |
| `handle` | `stoul` base 0 | none | Module handle to search. Without it, libkernel and libc are searched (by name or NID). |
| `pid`, `exec`, `tid`, `aid` | selector | running app | Target process. |

**Response:** the address as a hex string.

```json
{"RESPONSE": "0x80A2F4C0"}
```

**Errors:** `INVALID_ARGS` (3) when `name=` is missing (no `DETAIL`) or
`handle` is not a number (C++ exception text); `UNKNOWN_ERROR` (0) when the
symbol is not found (no `DETAIL`); selector errors.

**Notes:** Not under the target lock. Without `handle`, only libkernel and libc
are searched; use [`/get_all_modules`](#get_all_modules) for the handle of any
other module. (`/install_hooks` imports search every module.)

```sh
curl "http://192.168.1.50:2567/resolve_symbol?pid=97&name=sceKernelUsleep"
```

---

## `/rpc_call`

Calls a function in the target and returns its `rax`. The call runs on one of
the target's threads (lib-ptrace's `pt_call`) within a single attach, with a
10 s limit; the process runs during the call.

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `address` | `u64` | required, non-zero | The function's address. Use `0x` for hex: without it the digits are read as decimal. |
| `arg1` .. `arg14` | see below | integer 0 | Arguments, in prototype order. |
| `buf1` .. `buf14` | `hex` | none | A pointer argument: these bytes are copied into the process and their address is passed. |
| `pid`, `exec`, `tid`, `aid` | selector | running app | Target process. |

### Argument syntax

Positions `1`..`N` are taken in order, where `N` is the highest position given
with a non-empty `argN` or `bufN`. A position left out (or empty) below `N` is
the integer `0`. At each position `bufN` wins over `argN`.

Each `argN` is one of:

| Kind | Syntax | Examples | Passed as |
|---|---|---|---|
| Boolean | exactly `true` or `false` (lower case) | `true` | integer 1 / 0 |
| Integer | optional `-`, then decimal digits, or `0x`/`0X` and hex digits. A leading zero is decimal, never octal. No `+`. Must fit 64 bits; a negative value must fit `int64` and is passed as its two's complement. | `42`, `-1`, `0x7FFF0000`, `-0x10` | next integer register |
| Double | optional `-`, then a decimal number containing `.` and/or an exponent, or `inf`, `infinity`, `nan` (any case). Hex floats are refused. A value that overflows to infinity is refused. | `1.5`, `-2e3`, `.5`, `5.`, `nan` | next `xmm` register, 64-bit |
| Float | a double with an `f`/`F` suffix | `1.5f`, `-2e3f`, `inff` | next `xmm` register, low 32 bits |

`1f` is refused (no `.` or exponent, and not an integer).

**Register assignment** (SysV x86-64): integers, booleans and `bufN` pointers
go to `rdi`, `rsi`, `rdx`, `rcx`, `r8`, `r9` in order (6 at most, counted
together); doubles and floats go to `xmm0`..`xmm7` in order (8 at most). The two
sequences are independent, exactly as a C compiler would pass `f(int, double,
int)`. Stack arguments are not supported.

When at least one floating-point argument is given, the call goes through a
small stub mapped (RWX) in the process: it loads `xmm0..xmm<n-1>`, sets `al`
to `n` (what a variadic callee reads) and jumps to the function. Without
floating-point arguments no stub is used and `al` is not set. Variadic
functions (`printf`-style) take doubles, not floats.

**Buffers:** each `bufN` (at most 64 MiB) is mapped read/write in the process
(rounded up to whole pages), written, passed as a pointer, and unmapped after
the call. Its contents are **not** read back: the function's writes into it are
lost. To get output, allocate memory with
[`/allocate_memory`](memory.md#allocate_memory), pass its address as an
integer, and read it with [`/read_memory`](memory.md#read_memory).

**Response:** `rax` after the call, as a lower-case hex string (all 64 bits;
mask it yourself for `int`/`bool` returns). Floating-point return values
(`xmm0`) are not returned.

```json
{"RESPONSE": "0x0"}
```

**Errors:**

| Code | When / `DETAIL` |
|---|---|
| `INVALID_ARGS` (3) | `address= must be the function's address (0x hex or decimal)`; `bufN= is not hex bytes`; `bufN= is over 64MB`; `argN= ("...") is not true/false, an integer (0x hex or decimal) or a decimal floating-point value`; `argN= is a 7th integer/pointer argument - only 6 go in registers` (also for `bufN=`); `argN= is a 9th floating-point argument - only 8 go in registers`. All arguments are checked before the process is touched. |
| `OPERATION_FAILED` (12) | `could not attach to <pid>`; `could not map bufN= (<n> bytes) in the process`; `could not write bufN= into the process at 0x...`; `could not map the stub that loads the floating-point arguments`; `could not write the stub ...`; `remote call failed: <why>` (below). |
| `NOT_FOUND` (10), `NO_OPEN_APP` (4), `TARGET_BUSY` (7) | As above. |

`remote call failed:` reasons:

| Reason | Meaning |
|---|---|
| `the function did not return in time` | 10 s passed. The buffers and stub are left mapped in case it is still running (the text then adds `(its buffers were left mapped, in case it is still running)`). |
| `the function crashed or stopped on a signal before returning` | It faulted. The process is likely to crash once released. |
| `the process exited during the call` | |
| `the call could not be made or did not return` (optionally with an errno text) | Anything else. |

**Notes:**

- A wrong address or prototype crashes the target. The call hijacks one of the
  process's own threads, so a function that blocks or takes locks that thread
  holds can deadlock or time out.
- Do not use on system processes such as `SceShellUI`.

```sh
# f(const char *name, int count, double scale, float alpha):
# rdi = pointer to "Hello\0", rsi = 3, xmm0 = 1.5 (double), xmm1 = 0.5f, al = 2
curl "http://192.168.1.50:2567/rpc_call?pid=97&address=0x80A31230&buf1=48656C6C6F00&arg2=3&arg3=1.5&arg4=0.5f"
```

---

## `/install_shellcode`

Maps executable memory in the target and copies raw code into it. The code is
**not** run: call it with [`/rpc_call`](#rpc_call) or point a detour at it.

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `data` | `hex` | required | The code. |
| `size` | `u64` | the code's size | Bytes to reserve; must be at least the code's size and at most 64 MiB. Rounded up to whole pages. |
| `pid`, `exec`, `tid`, `aid` | selector | running app | Target process. |

**Response:** the address the code was written to.

```json
{"RESPONSE": "0x9D4C0000"}
```

**Errors:**

| Code | When / `DETAIL` |
|---|---|
| `INVALID_ARGS` (3) | `data= must be hex bytes`; `size= must cover the code, up to 64MB`. |
| `OPERATION_FAILED` (12) | `could not attach to <pid>`; `could not map executable memory`; `could not copy the code in`. |
| `NOT_FOUND` (10), `NO_OPEN_APP` (4), `TARGET_BUSY` (7) | As above. |

**PS4/PS5:** On the PS5 the memory is mapped read/write and then made RWX by the
kernel (`mprotect` inside a PS5 process cannot add execute); on the PS4 it is
mapped RWX directly. Same result.

**Notes:** Nexus keeps no record of the mapping; it stays until you free it
(see [`/free_memory`](memory.md#free_memory)) or the process exits.

```sh
curl "http://192.168.1.50:2567/install_shellcode?pid=97&data=B801000000C3"
```

---

## `/detour_method`

Redirects every call of a function to another address, keeping the original
callable through a trampoline.

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `address` | `u64` | required | The function to hook (its first instruction). |
| `destination` | `u64` | required | Where its calls go now. |
| `trampoline` | `u64` | new page | Where to put the trampoline: memory you mapped, at least 128 bytes. It is made RWX. 0 (or absent) maps a page of its own. |
| `pid`, `exec`, `tid`, `aid` | selector | running app | Target process. |

All three numbers are `u64`: write addresses with `0x`.

**What it does:**

1. Reads the function's first instructions (up to 64 bytes, only as far as the
   memory map vouches for them).
2. Takes the whole instructions covering 14 bytes, rewrites any that are
   rip-relative or relative branches so they work from another address, and
   appends an absolute jump back to the first instruction not moved. This
   trampoline must fit 128 bytes.
3. Refuses if any thread is stopped inside the bytes being replaced.
4. Writes the trampoline, then overwrites the function's first bytes with
   `mov r11, imm64; jmp r11` (14 bytes, NOP-padded to the instruction
   boundary). The jump reads no memory, so it works in execute-only (xotext)
   pages. `r11` is clobbered at the function's entry (it is caller-saved, so
   this is safe for normal code).
5. Records the detour in the hooks file (see [Persistence](#persistence)).

To call the original from your `destination` code, call the returned
trampoline with the same arguments. The destination must keep the function's
calling convention.

**Response:** the trampoline's address.

```json
{"RESPONSE": "0x9D4D0000"}
```

**Errors:**

| Code | When / `DETAIL` |
|---|---|
| `INVALID_ARGS` (3) | `address= and destination= are required`. |
| `OPERATION_FAILED` (12) | `could not place the detour: <why>`, where `<why>` is one of: `an address and a destination are both needed`; `could not attach to the process`; `could not read the function at 0x... (not mapped, or the memory map could not be read)`; `its first instructions cannot be moved: <reason>`; `its first instructions need more room than a trampoline has`; `the process's threads could not be read, so it is not safe to patch - try again`; `a thread is stopped inside the instructions the hook replaces - try again`; `no memory for the trampoline`; `could not make the trampoline memory at 0x... executable`; `could not write the trampoline`; `could not write the hook into the function`. Nothing is left changed on failure. |
| `NOT_FOUND` (10), `NO_OPEN_APP` (4), `TARGET_BUSY` (7) | As above. |

**PS4/PS5:** Writing into protected text first tries the kernel copy. If that
is refused, the PS4 lifts the page protection in the kernel's map for the
write and restores it; the PS5 makes the page RWX with the kernel's `mprotect`
and leaves it so.

**Notes:**

- Hooking the same function again stacks: the new hook goes over the old one,
  and [`/remove_detour`](#remove_detour) takes them off newest first.
- A `destination` that is not valid code crashes the target on the next call.

```sh
curl "http://192.168.1.50:2567/detour_method?pid=97&address=0x65FC10&destination=0x9D4C0000"
```

---

## `/remove_detour`

Takes the newest hook on a function out: the original bytes go back, and a
trampoline on a page of its own is freed once no thread runs in it. Works for
detours from `/detour_method` and for single hooks of a hook blob (the blob's
`<name>_og` then points straight at the original, see
[hooks.md](hooks.md#removing-hooks)). Works across payload restarts.

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `address` | `u64` | required | The hooked function (the `address` given to `/detour_method`). |
| `pid`, `exec`, `tid`, `aid` | selector | running app | Target process. |

**Behavior:** the original bytes are written back only if the function still
holds exactly the hook that was written (otherwise something was placed on top
of it), and only if no thread is stopped inside it. The trampoline page is
unmapped once no thread's `rip`, and no return address in the top 16 KiB of
any thread's stack, points into it; Nexus checks up to 10 times over about one
second, letting the process run in between.

**Response:**

| Key | Type | Meaning |
|---|---|---|
| `ADDRESS` | string | The function. |
| `RESTORED` | bool | Always true on success. |
| `FREED` | bool | `/detour_method` detours only: whether the trampoline page was unmapped. |
| `NOTE` | string | When not freed: `trampoline 0x...: <why>`. A trampoline in memory you supplied is never freed (`the trampoline is in memory the caller supplied`). |

```json
{"RESPONSE": {"ADDRESS": "0x65FC10", "RESTORED": true, "FREED": true}}
```

**Errors:**

| Code | When / `DETAIL` |
|---|---|
| `INVALID_ARGS` (3) | `address= (the hooked function) is required`. |
| `NOT_FOUND` (10) | `no hook of ours on 0x... in <pid>`; or selector errors. |
| `OPERATION_FAILED` (12) | `could not attach to <pid>`; `could not read the hooked function`; `the function has changed since it was hooked (hooked again on top?) - remove that first`; `the process's threads could not be read, so it is not safe to patch - try again`; `a thread is stopped inside the hook's jump - try again`; `could not write the original bytes back`. |
| `NO_OPEN_APP` (4), `TARGET_BUSY` (7) | As above. |

**Notes:** When the trampoline could not be freed it simply stays mapped
(harmless); the detour itself is already gone from the records.

```sh
curl "http://192.168.1.50:2567/remove_detour?pid=97&address=0x65FC10"
```
