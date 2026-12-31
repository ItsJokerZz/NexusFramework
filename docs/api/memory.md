# Process memory

Reading and writing another process's memory, allocating, freeing and
re-protecting memory in it, listing what was allocated, and dumping a loaded
module as an ELF. [`/read_many`](#read_many) and [`/write_many`](#write_many)
move many small pieces in one request.

Handlers: `source/commands/memory.cpp` (helpers in `source/utils/memory.cpp`).
Routes: `source/http/router.cpp`.

## Conventions on this page

- Every route accepts `GET` or `POST` (`HEAD` is treated as `GET`). Parameters
  come from the query string, a form body or a JSON body.
- Every JSON answer is `{"RESPONSE": <data>}`. Failures are also HTTP 200:
  `{"RESPONSE": {"ERROR": <code>, "MESSAGE": "...", "DETAIL": "..."}}`.
- **Connect**: a library caller (`X-Nexus-Library` header or `library=1`) must
  have called [`/connect`](connection.md#connect) first, else `NOT_CONNECTED`
  (1). Raw callers are never gated.
- **Target lock**: the route has the router's `TARGET` flag: it waits up to 10
  seconds for the daemon-wide target lock, then answers `TARGET_BUSY` (7). See
  [Target lock](processes.md#target-lock-the-routers-target-flag).
- **Process selector**: `pid=`, `exec=`, `tid=` (title id) or `aid=` (app id),
  first present one wins, default the running app, which is the **home
  screen (`SceShellUI`) when no game runs**. Errors: `NOT_FOUND` (10) when a
  selector matches nothing, `NO_OPEN_APP` (4) when nothing runs. Full rules:
  [Process selection](processes.md#process-selection).
- Parameter formats:
  - **hex**: base 16, `0x` optional (`0x400000` or `400000`).
  - **number**: decimal, or hex with `0x` (`4096` or `0x1000`; a leading zero
    is still decimal).
  - **hex bytes**: pairs of hex digits, spaces allowed between them, one
    optional leading `0x` (`9090`, `90 90`, `0x9090`). An odd digit count or no
    bytes at all is refused. In a query string send a space as `%20` (`+` is
    not read as a space here).
  - **bool**: `1`, `true`, `yes` or `on` (any case) is true, any other
    non-empty value is false, absent means the default.
  - A missing required or malformed **hex** / **number** answers
    `INVALID_ARGS` (3) with `DETAIL` naming the key (`"address= is required"`,
    `"length= must be a number (decimal, or hex with 0x), got \"zz\""`).
- Out of memory on the console (a very large `length`) answers
  `OPERATION_FAILED` (12) with a `DETAIL` that says so.
- Protection values use the usual bits: 1 read, 2 write, 4 execute.

## How these routes touch the process

- **Reads and plain writes go through the kernel** (`kernel_proc_copyout` /
  `kernel_proc_copyin`): the process is not attached and keeps running.
- **Allocate, free and protect (PS4) attach with ptrace.** The process is
  stopped for the length of the request, and the mmap / munmap / mprotect call
  runs inside it. If the process is already held by
  [`/suspend_process`](processes.md#suspend_process), that trace is reused; if
  the payload's debugger is attached, its trace is borrowed (the process is
  stopped and breakpoints lifted for the duration, then put back).
- **Breakpoints are invisible to reads.** Bytes the debugger replaced with
  `int3` are read back as the original code by `/read_memory` and
  `/dump_module`. A `/write_memory` over a breakpoint becomes that
  breakpoint's new original byte; the breakpoint stays armed.

| Route | Connect | Target lock | Process selector | Platforms |
|---|---|---|---|---|
| [`/read_memory`](#read_memory) | Yes | No | Yes | PS4, PS5 |
| [`/write_memory`](#write_memory) | Yes | Only for the protected-page fallback | Yes | PS4, PS5 (fallback differs) |
| [`/allocate_memory`](#allocate_memory) | Yes | Yes | Yes | PS4, PS5 (exec mapped differently) |
| [`/free_memory`](#free_memory) | Yes | Yes | Yes | PS4, PS5 |
| [`/memory_protection`](#memory_protection) | Yes | Yes | Yes | PS4, PS5 (PS5 does not attach) |
| [`/list_allocations`](#list_allocations) | Yes | No | Optional filter | PS4, PS5 |
| [`/dump_module`](#dump_module) | Yes | No | Yes | PS4, PS5 |

---

## `/read_memory`

Reads memory from a process, checked against its memory map.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `address` | hex | Required | Start address. |
| `length` | number | Required | Bytes, 1 to 64 MB (67108864). |
| `partial` | bool | Optional, default `false` | Zero-fill unmapped parts instead of failing. The read still fails when none of the range is mapped. |
| `raw` | bool | Optional, default `false` | Answer with a JSON text listing instead of the bytes. |
| `pid` / `exec` / `tid` / `aid` | selector | Optional, default the running app | The process. |

The range is checked against the process's memory map because the kernel
copy reads unmapped addresses as zeros instead of failing. When the map
cannot be read at all, the copy is trusted as is.

**Response:**

- Default: the bytes, as a download.

  | Header | Value |
  |---|---|
  | `Content-Type` | `application/octet-stream` |
  | `Content-Disposition` | `attachment; filename="memory.bin"` |
  | `Content-Length` | `length` |

- `raw=1`: a JSON string, each byte as `0x` and two uppercase hex digits
  followed by a space (also after the last byte):

  ```json
  {"RESPONSE": "0x48 0x89 0x5C 0x24 "}
  ```

**Errors:**

| Code | When |
|---|---|
| `INVALID_ARGS` (3) | `address` / `length` missing or malformed; `length` 0 or over 64 MB. |
| `OPERATION_FAILED` (12) | `"could not read <n> bytes at 0x... in pid <pid>: ..."`: part of the range is unmapped (without `partial`), none of it is mapped (with `partial`), or the kernel copy failed. Also when the console cannot allocate the buffer, or (with `raw=1`) the five-times-larger listing. |
| `NOT_FOUND` (10), `NO_OPEN_APP` (4) | Selection errors. |

```sh
curl -o code.bin "http://192.168.1.50:2567/read_memory?pid=112&address=400000&length=0x1000"
```

---

## `/write_memory`

Writes bytes into a process. Code and other read-only memory can be patched.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `address` | hex | Required | Start address. |
| `data` | hex bytes | Required | Bytes to write. Bounded only by the request size. |
| `pid` / `exec` / `tid` / `aid` | selector | Optional, default the running app | The process. |

**Behavior:**

1. A plain kernel write. The process keeps running. Most writes end here.
2. If that is refused (read-only or execute-only pages), the route takes the
   target lock (waiting up to 10 seconds), attaches (or reuses an existing
   trace), and writes with the page protection lifted:
   - **PS4:** the protection is lifted in the kernel's map for the duration of
     the write and then restored; the process does not run. If that fails
     too, a last resort calls `mprotect(RWX)` inside the process (it runs for
     that call) and leaves the pages RWX.
   - **PS5:** the pages are made RWX through the kernel, then written. They
     stay RWX afterwards.

**Response:** `"Action completed successfully."`

**Errors:**

| Code | When |
|---|---|
| `INVALID_ARGS` (3) | `address` missing or malformed; `"data= is required"`; `"data= is not hex"`. |
| `TARGET_BUSY` (7) | The fallback could not get the target lock within 10 seconds (`DETAIL` names the command holding it). |
| `OPERATION_FAILED` (12) | `"could not write <n> bytes at 0x... in pid <pid>: ..."`: the fallback failed too. The rest of `DETAIL` says whether the attach failed (with the errno, e.g. `EBUSY` when something else traces the process) or the range is unmapped / its protection could not be lifted. |
| `NOT_FOUND` (10), `NO_OPEN_APP` (4) | Selection errors. |

**Dangers:**

- A wrong write crashes the process. Without a selector and with no game
  running, the write goes to the home screen.
- The write is not atomic with respect to the running process: other threads
  may execute half-patched code while the bytes land.
- After a fallback write the page protection may stay RWX (see above).

```sh
curl "http://192.168.1.50:2567/write_memory?pid=112&address=401234&data=90%2090%2090"
```

---

## `/read_many`

Reads up to 65535 pieces of memory in one request. The parameters go in a JSON
body.

| Key | Type | Meaning |
|---|---|---|
| `items` | array | `{"address": "0x...", "length": n}` each. All lengths together: at most 16 MB. |
| `pid` / `exec` / `tid` / `aid` | selector | Optional, default the running app. |

**Response:** `LIST` holds one entry per item, in order: the bytes as hex, or
`null` for a piece that is not wholly mapped. `FAILED` counts the nulls.

```json
{"RESPONSE": {"COUNT": 2, "FAILED": 1, "LIST": ["64000000", null]}}
```

**Errors:** `INVALID_ARGS` (3) for a missing or empty `items`, a malformed item
or too much data; selection errors.

```sh
curl -d '{"pid": 112, "items": [{"address": "0x401000", "length": 4}, {"address": "0x10", "length": 4}]}' "http://192.168.1.50:2567/read_many"
```

---

## `/write_many`

Writes up to 65535 pieces in one request, each as
[`/write_memory`](#write_memory) would. The parameters go in a JSON body.

| Key | Type | Meaning |
|---|---|---|
| `items` | array | `{"address": "0x...", "data": "<hex bytes>"}` each, written in order. |
| `pid` / `exec` / `tid` / `aid` | selector | Optional, default the running app. |

**Response:** a piece that cannot be written does not stop the others.
`FAILED` lists those with their place in `items`.

```json
{"RESPONSE": {"COUNT": 2, "WRITTEN": 1, "FAILED": [{"INDEX": 1, "REASON": "..."}]}}
```

**Errors:** `INVALID_ARGS` (3) for a malformed body or item, before anything is
written; selection errors.

```sh
curl -d '{"pid": 112, "items": [{"address": "0x2A40C18", "data": "64000000"}]}' "http://192.168.1.50:2567/write_many"
```

---

## `/allocate_memory`

Maps new anonymous memory in a process and answers with its address.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `length` | number | Required | Bytes, above 0. The mapping is page-sized (16 KB pages). |
| `prot` | number | Optional, default `3` (read, write) | 1 to 7: 1 read, 2 write, 4 execute. |
| `address` | hex | Optional | Where the memory should go, a multiple of `0x4000`. It is a hint: when something is already there the kernel picks another place, so use the address in the answer. |
| `pid` / `exec` / `tid` / `aid` | selector | Optional, default the running app | The process. |

**PS4 / PS5:** PS4 maps with the requested protection directly. A PS5
process cannot map executable memory itself, so the memory is mapped RW and,
when `prot` includes execute, the kernel raises the protection afterwards
(if that fails, the mapping is removed and the request fails).

**Behavior:** attaches with ptrace (the process stops for the request) and
runs `mmap` inside the process. The allocation is recorded for
[`/list_allocations`](#list_allocations), rounded up to 16 KB.

**Response:** the address as a string, `0x` and **lowercase** hex (other
routes use uppercase).

```json
{"RESPONSE": "0x2a0640000"}
```

**Errors:**

| Code | When |
|---|---|
| `INVALID_ARGS` (3) | `length` missing, malformed or 0 (`"length= must be above 0"`); `prot` malformed, 0 or above 7 (`"prot must be 1-7"`). |
| `OPERATION_FAILED` (12) | The attach failed (`DETAIL`: `"could not attach to pid <n>: ..."`, noting `EBUSY` / exited process / pid 0), or `mmap` (or the PS5 protection change) failed (`"mmap of <n> bytes (prot <p>) in pid <pid> failed (returned <r>)"`). |
| `TARGET_BUSY` (7) | Another target command held the lock for 10 seconds. |
| `NOT_FOUND` (10), `NO_OPEN_APP` (4) | Selection errors. |

```sh
curl "http://192.168.1.50:2567/allocate_memory?pid=112&length=0x4000&prot=7"
```

---

## `/free_memory`

Unmaps a range in a process.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `address` | hex | Required | Start of the range. |
| `length` | number | Required | Bytes. |
| `pid` / `exec` / `tid` / `aid` | selector | Optional, default the running app | The process. |

**Behavior:** attaches with ptrace and runs `munmap` inside the process.
Whatever part of a recorded allocation the range covers is dropped from
[`/list_allocations`](#list_allocations); parts outside it stay listed.

**Response:** `"Action completed successfully."`

**Errors:**

| Code | When |
|---|---|
| `INVALID_ARGS` (3) | `address` / `length` missing or malformed; `length` is 0. |
| `OPERATION_FAILED` (12) | The attach failed (`"could not attach to pid <n>: ..."`), or `munmap` failed (`"munmap of <n> bytes at 0x... in pid <pid> failed (returned <r>)"`). |
| `TARGET_BUSY` (7) | Another target command held the lock for 10 seconds. |
| `NOT_FOUND` (10), `NO_OPEN_APP` (4) | Selection errors. |

**Dangers:** The range is not checked against what `/allocate_memory` handed
out. Any mapping can be removed, and unmapping memory the process still uses
crashes it.

```sh
curl "http://192.168.1.50:2567/free_memory?pid=112&address=2a0640000&length=0x4000"
```

---

## `/memory_protection`

Changes the protection of a range in a process.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `address` | hex | Required | Start of the range. |
| `length` | number | Required | Bytes. |
| `prot` | number | Required | Protection bits, only those in `0xF`: 1 read, 2 write, 4 execute, 8 `VM_PROT_COPY`. `0` (no access) is accepted. |
| `pid` / `exec` / `tid` / `aid` | selector | Optional, default the running app | The process. |

**PS4 / PS5:** PS4 attaches with ptrace and runs `mprotect` inside the
process. PS5 changes it through the kernel without attaching (and can add
execute, which the process could not do itself).

**Behavior:** recorded allocations in the range take the new protection.

**Response:** `"Action completed successfully."`

**Errors:**

| Code | When |
|---|---|
| `INVALID_ARGS` (3) | A parameter missing or malformed; `prot` has bits outside `0xF`. |
| `OPERATION_FAILED` (12) | The change failed, or on PS4 the attach did (`"could not set protection 0x... on <n> bytes at 0x... in pid <pid> (not mapped, not attachable, or refused by the kernel)"`). |
| `TARGET_BUSY` (7) | Another target command held the lock for 10 seconds. |
| `NOT_FOUND` (10), `NO_OPEN_APP` (4) | Selection errors. |

**Dangers:** Removing access from memory the process uses (for example
`prot=0` or dropping execute from code) crashes it on its next access.

```sh
curl "http://192.168.1.50:2567/memory_protection?pid=112&address=401000&length=0x4000&prot=7"
```

---

## `/list_allocations`

What [`/allocate_memory`](#allocate_memory) handed out and is still there.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `pid` / `exec` / `tid` / `aid` | selector | Optional | Only this process's allocations. Without one, every process's (there is no running-app default here). |

**Behavior:**

- The record lives in the payload's memory: it is empty after the payload is
  reloaded, and keeps at most 4096 entries (the oldest is dropped).
- Each call prunes it: entries of processes that exited, of a pid now used by
  a different process, and of memory no longer mapped (freed by the game
  itself, for example) are removed for good. Pruning covers every process,
  even when the answer is filtered.

**Response:**

| Key | Type | Meaning |
|---|---|---|
| `COUNT` | integer | Entries returned. |
| `LIST[].PID` | integer | Process. |
| `LIST[].NAME` | string | Process name. |
| `LIST[].TID` | string | Title id (empty when none). |
| `LIST[].ADDRESS` | string | Start, uppercase hex. |
| `LIST[].LENGTH` | integer | Bytes, rounded up to 16 KB. |
| `LIST[].PROT` | integer | Current protection from the memory map (the recorded one when the map could not be read). |
| `LIST[].AGE` | integer | Seconds since it was allocated. |

```json
{"RESPONSE": {"COUNT": 1, "LIST": [
  {"PID": 112, "NAME": "eboot.bin", "TID": "CUSA00001", "ADDRESS": "0x2A0640000", "LENGTH": 16384, "PROT": 7, "AGE": 95}
]}}
```

**Errors:** `NOT_FOUND` (10) when a selector was given and matches nothing.

```sh
curl "http://192.168.1.50:2567/list_allocations?pid=112"
```

---

## `/dump_module`

Streams a loaded module, as it sits in memory, back as an ELF: one `PT_LOAD`
per mapped segment, at its real address and with its real permissions, so
IDA or Ghidra can load it in place.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `pid` / `exec` / `tid` / `aid` | selector | Optional, default the running app | The process. |
| `module` | string | Optional | Module name, exact match with case ignored (`libc.prx`). No prefix matching and no `main` alias here (unlike [`/get_base_address`](processes.md#get_base_address)). |
| `handle` | number | Optional | Module handle, used when `module` is not given. |
| `info` | bool | Optional, default `false` | Answer with the layout as JSON instead of the file. |

**Module choice:** `module` if given, else `handle` if given, else handle 0
(the executable); with neither parameter and no handle 0, the first module
in the list.

**Segments:** starting at the module's base, every mapping that carries the
same map name as the one holding the base and has any access; guard pages
(no access) are skipped, and the module ends at the first accessible mapping
named for something else.

**Response, default:** binary.

| Header | Value |
|---|---|
| `Content-Type` | `application/octet-stream` |
| `Content-Disposition` | `attachment; filename="<owner>_<module>.elf"`: the title id (or `pid<N>` when there is none) and the module name up to its first `.`, other characters than letters, digits, `_`, `-`, `.` replaced by `_`. E.g. `CUSA00001_eboot.elf`. |
| `Content-Length` | Header plus all segments |

File layout: an ELF64 header (`ET_EXEC`, x86-64, FreeBSD ABI, `e_entry` = the
module's entry point) and the program headers, padded to 16 KB, then each
segment's bytes in order. There are no section headers. Pages that cannot be
read come back as zeros; breakpoints come back as the original code. The
process keeps running during the dump, so writable segments are not a
consistent snapshot.

**Response, `info=1`:**

| Key | Type | Meaning |
|---|---|---|
| `MODULE` | string | Module name. |
| `HANDLE` | integer | Module handle. |
| `BASE` | string | Base address. |
| `ENTRY` | string | Entry point. |
| `FILE` | string | The file name the download would use. |
| `SIZE` | integer | Bytes the download would have. |
| `SEGMENTS[].START` | string | Segment start. |
| `SEGMENTS[].SIZE` | integer | Segment bytes. |
| `SEGMENTS[].PROT` | integer | Protection bits. |

```json
{"RESPONSE": {"MODULE": "eboot.bin", "HANDLE": 0, "BASE": "0x400000", "ENTRY": "0x401000",
  "FILE": "CUSA00001_eboot.elf", "SIZE": 40206336, "SEGMENTS": [
    {"START": "0x400000", "SIZE": 23068672, "PROT": 5},
    {"START": "0x1A04000", "SIZE": 17121280, "PROT": 3}
]}}
```

**Errors** (only before the download starts):

| Code | When |
|---|---|
| `NOT_FOUND` (10) | `"no modules in that process"`, `"no such module in that process"`, `"the module's base is not mapped"`, `"nothing readable in the module"`; and selection errors. |
| `NO_OPEN_APP` (4) | Selection error. |
| `INVALID_ARGS` (3) | `handle` malformed. |

If the client goes away mid-download, the dump stops and the connection is
closed.

```sh
curl -OJ "http://192.168.1.50:2567/dump_module?tid=CUSA00001"
curl "http://192.168.1.50:2567/dump_module?pid=112&module=libc.prx&info=1"
```
