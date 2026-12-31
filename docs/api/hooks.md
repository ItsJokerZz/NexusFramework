# Hook blobs

A hook blob is raw, position-independent x86-64 code with a small symbol table
on its end. Nexus copies it into a process, fills in the functions it imports
from that process, runs its `_start`, and hooks the functions it names, each
with a trampoline that still runs the original. `_stop` and
`/uninstall_hooks` take it all out again, also after the payload restarts.

Handlers: `source/commands/injection.cpp` (`install_hooks`,
`uninstall_hooks`, `list_hooks`). Writing and building a blob:
`source/test_hook/` (`nexus_hook.h` and `Makefile`; your code goes in `shell.cpp`).

The same blobs are installed by the web UI (Processes > Inject > Hook blob) and
the .NET library (`InstallHooks` / `UninstallHooks`).

> **Danger.** A blob runs inside the target with no protection. A bug in
> `_start`, a hook, or a wrong hook address crashes the game. Never install
> blobs into system processes such as `SceShellUI`. With no selector and no
> game running, "the running app" resolves to `SceShellUI`, so pass a selector.

## Conventions on this page

- Every route accepts `GET` or `POST`; parameters come from the query string,
  a form body or a JSON body. Answers are `{"RESPONSE": <data>}`; errors are
  `{"RESPONSE": {"ERROR": <code>, "MESSAGE": "...", "DETAIL": "..."}}`.
- **Connect**: none of these routes is `OPEN`; a library caller must
  [`/connect`](connection.md#connect) first or gets `NOT_CONNECTED` (1).
- **Target lock**: `TARGET` routes wait up to 10 s for the daemon-wide target
  lock, then answer `TARGET_BUSY` (7).
- **Process selector**: `pid=`, `exec=`, `tid=` or `aid=`, else the running app;
  see [Process selection](processes.md#process-selection). No match:
  `NOT_FOUND` (10); nothing running at all: `NO_OPEN_APP` (4).
- `u64` numbers are decimal, or hex with `0x` (a leading `0` is decimal); a
  malformed value answers `INVALID_ARGS`. Write addresses with `0x`.

| Route | Connect | Target lock | Process selector | Platforms |
|---|---|---|---|---|
| [`/install_hooks`](#install_hooks) | Yes | Yes | Yes | PS4, PS5 |
| [`/uninstall_hooks`](#uninstall_hooks) | Yes | Yes | Yes | PS4, PS5 |
| [`/list_hooks`](#list_hooks) | Yes | No | Yes (unless `all=1`) | PS4, PS5 |

Single hooks (of a blob, or from `/detour_method`) are removed with
[`/remove_detour`](injection.md#remove_detour).

---

## Writing a blob

`nexus_hook.h` provides four macros. Everything they declare is `extern "C"`,
so the symbol names are exactly the names you write.

```cpp
#include "nexus_hook.h"

// A function of the process, filled in by Nexus, then called by that name.
NX_IMPORT(int, snprintf, char *, size_t, const char *, ...);
NX_IMPORT(void, sceKernelDebugOutText, int, const char *);

// Hooks the function at 0x65FC10. DB_FindXAssetHeader_og runs the original.
NX_HOOK(void *, DB_FindXAssetHeader, 0x65FC10, int32_t type, const char *name, void *a3)
{
  return DB_FindXAssetHeader_og(type, name, a3);
}

// Runs once, after the imports are filled and before any hook is placed.
// Its return value comes back as START_RESULT.
NX_START
{
  sceKernelDebugOutText(0, "blob up\n");
  return 0;
}

// Optional. Runs on uninstall, before any hook comes off. Undo what NX_START
// did to the process. Its return value comes back as STOP_RESULT.
NX_STOP
{
  return 0;
}
```

| Macro | Emits | Meaning |
|---|---|---|
| `NX_IMPORT(ret, fn, args...)` | an 8-byte function pointer `fn` in section `.nx_import` | Import slot. Nexus writes `fn`'s address in the process into it. |
| `NX_HOOK(ret, fn, address, args...)` | `fn_og`, an 8-byte pointer initialised to `address`; and the function `fn_hk` | A hook on the function at `address` (an absolute address in the process). The body you write is `fn_hk`. |
| `NX_START` | `int _start(void)` | Required. |
| `NX_STOP` | `int _stop(void)` | Optional. |

Rules for raw code:

- No SDK or libc headers. Compiler headers (`<stdint.h>`) and `__builtin_*`
  are fine. Everything from the process comes through `NX_IMPORT`.
- Nothing is relocated. A global must not start out holding the address of
  something inside the blob (a string, a function, another global); set such
  pointers at run time, in `NX_START`. Plain numbers, including addresses in
  the game, are fine.
- `memcpy`, `memset`, `memmove` and `memcmp` come from the header (the compiler
  emits calls to them on its own), so they cannot be imports.
- If `NX_START` hands the game a pointer into the blob (a callback, a patched
  function pointer), `NX_STOP` must put the old value back: after uninstall the
  blob's memory is freed.

Reserved symbol names (the installer acts on them, see below): `_start`,
`_stop`, `__nx_end`, anything starting with `nx_import_`, and any pair
`<name>_og` / `<name>_hk`.

## Building a blob

Requirements on the build machine: `clang++`, `ld.lld`, `llvm-objcopy`,
`llvm-nm` and `python3`.

```sh
cd source/test_hook
make            # builds shell.bin from shell.cpp
make SRC=my_hook.cpp   # another source file; the output is still shell.bin
```

What the Makefile does:

1. Compiles for `x86_64-unknown-freebsd`, freestanding, `-fPIC -Oz`, no
   exceptions, RTTI, stack protector or unwind tables.
2. Links at address 0 with an inline linker script: `.text`, `.rodata`,
   `.data`, then `.nx_import` (8-aligned), then `.bss` (8-aligned), then the
   symbol `__nx_end`.
3. `llvm-objcopy -O binary` gives the image bytes (`.bss` is not in the file).
4. A Python step reads `llvm-nm --defined-only` and appends the symbol table:
   every defined code/data symbol (`T t D d R r B b`) by offset, with the
   import slots (data symbols inside `.nx_import`) renamed `nx_import_<fn>`,
   plus `__nx_end`. It fails if there is no `_start`, and prints the imports,
   hooks and whether `_stop` exists.

The result, `shell.bin`, is what `/install_hooks` takes.

## Blob format

```
+---------------------------+  offset 0
| image bytes               |  .text .rodata .data .nx_import (objcopy -O binary)
+---------------------------+  offset T  (= image size in the file)
| name\0 offset:u32         |  symbol table entry 1
| name\0 offset:u32         |  ...
| name\0 offset:u32         |  entry count
+---------------------------+
| count:u32                 |
| T:u32                     |  where the table starts
| magic:u32 = 0x584E4600    |  bytes 00 46 4E 58 on disk ("NXF\0" read as a big-endian word)
+---------------------------+  end of file
```

All integers are little-endian. Offsets are from the start of the image.

Validation (`INVALID_ARGS` with the quoted `DETAIL` on failure):

| Check | `DETAIL` |
|---|---|
| File at least 12 bytes, last 4 bytes are the magic. | `no NXF symbol table at the end - build the blob with test_hook's Makefile` |
| `T` non-zero and not past the trailer; `count` 1..4096. | `the NXF symbol table is malformed` |
| Every entry (NUL-terminated name + u32) fits before the trailer. | `the NXF symbol table runs past its end` |
| The image is at most 64 MiB (`__nx_end` included). | `__nx_end puts the image over 64MB` |
| `_start` exists and lies inside the image bytes (`< T`). | `the blob has no _start` |
| Each `nx_import_<fn>` is 8-aligned and its 8 bytes lie inside the image (`.bss` allowed). | `nx_import_<fn> is not an 8-byte slot inside the image` |
| For each `<name>_og` that has a matching `<name>_hk`: the slot is 8-aligned and inside the file's image bytes, and `_hk` is inside them too. | `<name>_og must be an initialised 8-byte slot (NX_HOOK declares it)` |
| ... and the slot's initial value (the address to hook) is non-zero. | `<name>_og does not say which function to hook` |
| At most `PAGE_SIZE / 128` hooks (all trampolines share one page: 128 with 16 KiB pages). | `too many hooks in one blob` |

Symbol meanings:

| Symbol | Meaning |
|---|---|
| `_start` | Entry, run once after the imports are written. |
| `_stop` | Optional; run first on uninstall. |
| `__nx_end` | End of the image including `.bss`. When it is beyond `T`, the image is that long and everything from `T` on is zeroed (the table itself is not copied). |
| `nx_import_<fn>` | 8-byte slot that receives the address of `<fn>` in the process. |
| `<name>_og` | 8-byte slot. In the file it holds the address of the function to hook. Once hooked it holds the trampoline, so calling through it runs the original. |
| `<name>_hk` | The hook function that the original's callers now reach. |

An `_og` symbol without a matching `_hk` is ignored. Other symbols are ignored.
A name is used as-is (`std::map`, so duplicate names collapse to one entry).

### Import resolution

Each `nx_import_<fn>` is resolved in the process: first libkernel and libc (by
name, or by NID when `<fn>` is one), then every loaded module in module-list
order. Since `<fn>` comes from a C identifier, imports are by name in
practice. All imports are resolved before anything is mapped; any missing one
fails the install with nothing changed.

---

## `/install_hooks`

Installs a hook blob into the target.

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `path` | string | `path` or `data` | The blob as a file on the console. Wins over `data`. |
| `data` | hex | `path` or `data` | The blob as hex bytes (`0x` optional, spaces ignored). |
| `name` | string | the file name of `path`, else empty | Label shown by `/list_hooks`. |
| `pid`, `exec`, `tid`, `aid` | selector | running app | Target process. |

**What happens, in order:**

1. The blob is read and validated (see [Blob format](#blob-format)).
2. The target is attached; every import is resolved.
3. The image is built: the file's image bytes, zeros up to `__nx_end`, the
   import addresses written into their slots. It is mapped RWX
   (page-rounded) and written. If the blob has hooks, one more RWX page is
   mapped for the trampolines (128 bytes each).
4. The blob is recorded in the hooks file, so `/uninstall_hooks` can remove it
   even if a later step fails.
5. `_start` runs on a new thread in the process, with no arguments and a 10 s
   limit. If the debugger is attached it lets go of the process meanwhile.
   If `_start` does not finish, no hook is placed and the call fails (the blob
   stays mapped and recorded).
6. Each hook is placed, in alphabetical order of its name, exactly like
   [`/detour_method`](injection.md#detour_method) (same relocation, thread
   check and 14-byte `mov r11; jmp r11`), with the trampoline at
   `trampolines + i * 128`. `<name>_og` is pointed at the trampoline after the
   trampoline is written and before the jump goes in, so a hook that fires at
   once already calls the real original. A hook that fails is reported in its
   entry and its `_og` still points at the original function; the others are
   placed anyway.

**Response:**

| Key | Type | Meaning |
|---|---|---|
| `BASE` | string | Where the blob was mapped. Pass to `/uninstall_hooks`. |
| `SIZE` | integer | Image size in bytes (with `.bss`). |
| `ENTRY` | string | Address of `_start`. |
| `IMPORTS` | array | `{NAME, ADDRESS}` for each import. |
| `START_RESULT` | integer | `rax` after `_start` (see note). |
| `HOOKS` | array | One per hook: `NAME`, `ORIGINAL` (hooked function), `HOOK` (`_hk` address), and `TRAMPOLINE` on success or `ERROR` (the reason, as in `/detour_method`) on failure. |
| `PLACED` | integer | Hooks placed. Compare with the length of `HOOKS`. |

```json
{"RESPONSE": {
  "BASE": "0x9E3A0000", "SIZE": 9216, "ENTRY": "0x9E3A1C40",
  "IMPORTS": [{"NAME": "sceKernelDebugOutText", "ADDRESS": "0x80A0E1D0"}, {"NAME": "snprintf", "ADDRESS": "0x80B42A60"}],
  "START_RESULT": 0,
  "HOOKS": [{"NAME": "DB_FindXAssetHeader", "ORIGINAL": "0x65FC10", "HOOK": "0x9E3A0120", "TRAMPOLINE": "0x9E3B0000"}],
  "PLACED": 1}}
```

**Errors:**

| Code | When / `DETAIL` |
|---|---|
| `INVALID_ARGS` (3) | `give path= (the blob on the console) or data= (as hex)`; `the blob is over 64MB`; any validation message above. |
| `NOT_FOUND` (10) | `could not read <path>` (missing, unreadable or empty file); `not found in the process: fn1, fn2` (imports); selector errors. |
| `OPERATION_FAILED` (12) | `could not attach to <pid>`; `could not map executable memory`; `could not copy the blob in`; `could not map the trampolines`; `_start did not return within 10s - the blob stays at 0x..., no hooks were placed`; `_start could not be run - the blob stays at 0x..., no hooks were placed`. |
| `NO_OPEN_APP` (4), `TARGET_BUSY` (7) | As above. |

**PS4/PS5:** On the PS5, RWX memory is mapped read/write and made executable
by the kernel; the PS4 maps it RWX directly. When the kernel copy cannot write
the hooked function's text, the PS4 lifts the page protection for the write and
restores it, while the PS5 makes the page RWX and leaves it so.

**Notes:**

- `START_RESULT` is the full 64-bit `rax`; `_start` returns an `int`, so only
  the low 32 bits are meaningful (a negative return can show as a large
  positive number).
- Installing the same blob twice installs two copies, and their hooks stack.

```sh
curl "http://192.168.1.50:2567/install_hooks?pid=97&path=/data/hooks/shell.bin&name=gsc_loader"
```

---

## `/uninstall_hooks`

Takes a blob out of the target: `_stop` first, then every hook it still has
(newest first), then its memory and trampoline page once no thread runs in
them.

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `base` | `u64` | required | `BASE` from `/install_hooks` or `/list_hooks`. Needs the `0x`. |
| `pid`, `exec`, `tid`, `aid` | selector | running app | Target process (must be the one the blob is in). |

**What happens, in order:**

1. The blob record for this pid and base is looked up (works after a payload
   restart: records come from the hooks file).
2. If the blob has `_stop` and it has not run yet, it runs on a new thread
   (10 s limit, the debugger lets go meanwhile). If it fails, nothing is taken
   out. Once it has run it is never run again, even if later steps fail.
3. Each hook of the blob is restored as in
   [`/remove_detour`](injection.md#remove_detour): only if the function still
   holds exactly that hook and no thread is stopped inside it. Its `_og` slot is
   set back to the original function.
4. If every hook came off, the blob mapping and the trampoline page are
   unmapped once no thread's `rip`, and no return address in the top 16 KiB of
   any thread's stack, points into them (up to 10 checks over about a second,
   the process running in between). Then the record is dropped.

If a hook could not be restored, or the memory is still in use, the blob stays
mapped and recorded; call `/uninstall_hooks` again later to finish.

**Response:**

| Key | Type | Meaning |
|---|---|---|
| `BASE` | string | The blob. |
| `NAME` | string | Its label. |
| `STOP_RESULT` | integer | Present when `_stop` ran in this call: `rax` after it (low 32 bits meaningful). |
| `HOOKS` | array | One per hook handled: `NAME`, `ADDRESS`, `RESTORED`, and `ERROR` when not restored. |
| `RESTORED` | integer | Hooks restored. |
| `FREED` | bool | Whether the memory was unmapped. |
| `NOTE` | string | Why not freed: `not every hook could be taken out, so the blob stays mapped`, or `the blob: <why>` (for example a thread still running in it). |

```json
{"RESPONSE": {"BASE": "0x9E3A0000", "NAME": "gsc_loader", "STOP_RESULT": 0, "HOOKS": [{"NAME": "DB_FindXAssetHeader", "ADDRESS": "0x65FC10", "RESTORED": true}], "RESTORED": 1, "FREED": true}}
```

**Errors:**

| Code | When / `DETAIL` |
|---|---|
| `INVALID_ARGS` (3) | `base= (the blob's address) is required`. |
| `NOT_FOUND` (10) | `no hook blob of ours at 0x... in <pid>`; selector errors. |
| `OPERATION_FAILED` (12) | `_stop did not return within 10s - nothing was taken out`; `_stop could not be run - nothing was taken out`; `could not attach to <pid>`. |
| `NO_OPEN_APP` (4), `TARGET_BUSY` (7) | As above. |

**Notes:** If `_start` failed during install, `_stop` still runs here (it is
recorded with the blob). Write `_stop` so it is safe after a partial `_start`.

```sh
curl "http://192.168.1.50:2567/uninstall_hooks?pid=97&base=0x9E3A0000"
```

---

## `/list_hooks`

Lists the hook blobs and detours Nexus has placed. Only the records are read;
the process is not touched.

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `all` | bool | false | List every process. Without it only the target process. |
| `pid`, `exec`, `tid`, `aid` | selector | running app | Target process (ignored with `all=1`). |

**Response:**

| Key | Type | Meaning |
|---|---|---|
| `BLOBS` | array | One per blob: `PID`, `BASE`, `SIZE`, `NAME`, `HAS_STOP` (`_stop` exists and has not run yet), `HOOKS` (its placed hooks: `NAME`, `ADDRESS`, `HOOK`, `TRAMPOLINE`). |
| `DETOURS` | array | Detours from `/detour_method`: `PID`, `ADDRESS`, `DESTINATION`, `TRAMPOLINE`, `SIZE` (bytes overwritten in the function). |

```json
{"RESPONSE": {
  "BLOBS": [{"PID": 97, "BASE": "0x9E3A0000", "SIZE": 9216, "NAME": "gsc_loader", "HAS_STOP": true,
             "HOOKS": [{"NAME": "DB_FindXAssetHeader", "ADDRESS": "0x65FC10", "HOOK": "0x9E3A0120", "TRAMPOLINE": "0x9E3B0000"}]}],
  "DETOURS": [{"PID": 97, "ADDRESS": "0x7E9730", "DESTINATION": "0x9D4C0000", "TRAMPOLINE": "0x9D4D0000", "SIZE": 14}]}}
```

**Errors:** selector errors (`NOT_FOUND` (10), `NO_OPEN_APP` (4)) unless
`all=1`.

**Notes:** Not under the target lock. Records of processes that have exited
are dropped (and the file rewritten) whenever the list is read.

```sh
curl "http://192.168.1.50:2567/list_hooks?all=1"
```

---

## Removing hooks

- **Whole blob:** [`/uninstall_hooks`](#uninstall_hooks).
- **One hook of a blob:** [`/remove_detour`](injection.md#remove_detour) with
  the hooked function's address. The original bytes go back and that hook's
  `<name>_og` is pointed straight at the original, so blob code that still
  calls it keeps working. The blob and its trampoline page stay mapped (no
  `FREED` in the answer); `/uninstall_hooks` later skips that hook.
- **Hooks on top of each other** (two blobs, or a blob and a detour, on one
  function) come off newest first. Removing an older one while a newer one
  covers it fails with `the function has changed since it was hooked`.

## Persistence across payload restarts

Every blob and detour is recorded in `/data/NexusFramework/hooks.json`,
rewritten (via a temporary file and `rename`) on every change. The payload reads
it the first time a hook route runs after it starts, so blobs and detours placed
by an earlier run can still be listed and removed. The hooks themselves live in
the target and keep working whether the payload runs or not; `/unload` and
`/disconnect` do not remove them.

Each record carries `PID` and `PROC`, the kernel's `struct proc` address of
that process. A record whose process no longer exists, or whose pid now belongs
to another process, is dropped. Detour records without matching `ORIGINAL` and
`PATCH` bytes are dropped on load (they could never be verified or undone).

```json
{
  "BLOBS": [
    {"PID": 97, "PROC": "0xFFFFA1B2C3D4E000", "BASE": "0x9E3A0000", "MAPPED": 16384, "SIZE": 9216,
     "TRAMPOLINES": "0x9E3B0000", "STOP": "0x9E3A1D00", "NAME": "gsc_loader"}
  ],
  "DETOURS": [
    {"PID": 97, "PROC": "0xFFFFA1B2C3D4E000", "ADDRESS": "0x65FC10", "DESTINATION": "0x9E3A0120",
     "TRAMPOLINE": "0x9E3B0000", "OWN_PAGE": false, "ORIGINAL": "4883EC284889F2", "PATCH": "49BB2001...",
     "BLOB": "0x9E3A0000", "SLOT": "0x9E3A2010", "NAME": "DB_FindXAssetHeader"}
  ]
}
```

| Blob key | Meaning |
|---|---|
| `MAPPED` | Bytes mapped for the image (page-rounded). |
| `SIZE` | Image size. |
| `TRAMPOLINES` | The trampoline page; `0x0` when the blob has no hooks. |
| `STOP` | `_stop`'s address; `0x0` without one or once it has run. |

| Detour key | Meaning |
|---|---|
| `TRAMPOLINE`, `OWN_PAGE` | The trampoline, and whether it has a page of its own that Nexus frees. |
| `ORIGINAL`, `PATCH` | The function's original bytes and the hook written over them (hex). |
| `BLOB`, `SLOT`, `NAME` | For a blob's hook: the blob's base, its `<name>_og` slot and the hook name; `0x0`/empty for `/detour_method`. |

The file is internal state, not an interface: do not edit it while the payload
runs.
