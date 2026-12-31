# Processes

Listing processes, the running app, per-process details, module bases,
threads and memory maps; and killing, suspending and resuming a process.

Handlers: `source/commands/process.cpp` (selection and lookups in
`source/utils/process.cpp`). Routes: `source/http/router.cpp`.

## Conventions on this page

- Every route accepts `GET` or `POST` (`HEAD` is treated as `GET`). Parameters
  come from the query string, a form body or a JSON body.
- Every JSON answer is `{"RESPONSE": <data>}`. Failures are also HTTP 200:
  `{"RESPONSE": {"ERROR": <code>, "MESSAGE": "...", "DETAIL": "..."}}`.
- **Connect**: a library caller (`X-Nexus-Library` header or `library=1`) must
  have called [`/connect`](connection.md#connect) first, else `NOT_CONNECTED`
  (1). Raw callers are never gated.
- **bool**: `1`, `true`, `yes` or `on` (any case) is true, any other non-empty
  value is false, absent means the default.
- Addresses in responses are `0x` followed by uppercase hex, unless a route
  says otherwise.

## Target lock (the router's `TARGET` flag)

Routes marked **Target lock: Yes** carry the `TARGET` flag in the route table.
The flag does not choose a process; it serializes. Such a route runs only
while it holds the one daemon-wide target lock that every ptrace-driving
command shares (the debugger, injection, allocation, suspend/resume, kill),
so two commands never drive a traced process at the same time. It waits up to
10 seconds for the lock, then answers `TARGET_BUSY` (7) without running; that
answer is safe to retry, and its `DETAIL` names the route holding the lock
when the router knows it. Routes without the flag (reads of process state,
memory reads) stay answerable while a long target command runs.

## Process selection

Routes marked **Process selector: Yes** pick their process from these
parameters. The first one that is present and non-empty wins, in this order;
the rest are ignored.

| Order | Parameter | Format | Matches |
|---|---|---|---|
| 1 | `pid` | decimal, or hex with `0x` | The process with that pid. It must exist and be at most `0x7FFFFFFF`. |
| 2 | `exec` | string, case ignored | The process name (`eboot.bin`, `default.elf`, `SceShellUI`). An exact match wins. Otherwise the first process, in process-list order, whose name starts with the given text (`default` finds `default.elf`), or whose stored name is a prefix of it: the kernel keeps only the first 19 characters of a name, so `SecureWebProcess.self` matches `SecureWebProcess.se`. |
| 3 | `tid` | string, case ignored | Title id (`CUSA00001`, `PPSA00002`). Uppercased, then matched exactly. |
| 4 | `aid` | decimal, or hex with `0x` | App id, as `AID` in [`/get_proc_list`](#get_proc_list). |
| - | *(none)* | | The running app: the foreground game or app. When none runs, the home screen is **not** used: the route answers `NO_OPEN_APP` (see below). |

When several processes share a title id or app id (a game and its helper
processes), `eboot.bin`, or `SceShellUI`, is chosen over the others; otherwise
the first match.

**Errors from selection:**

| Code | When |
|---|---|
| `NOT_FOUND` (10) | A selector was given but matches nothing, or `pid` / `aid` is not a number (a leading zero is decimal, not octal). `DETAIL` says which (`"no process with pid 1234"`, `"no process named like 'foo'"`, `"no process for title id CUSA00001"`, `"pid= is not a number"`). |
| `NO_OPEN_APP` (4) | No selector was given and no game or app is running: the home screen (`SceShellUI`) is never picked by default. `DETAIL`: `"no game is running (the home screen is only used when named with pid= or exec=SceShellUI)"`. |

**Caveats:**

- **The home screen is never a default.** Without a selector and with no game
  running, every route that reads, scans, writes, attaches or suspends answers
  `NO_OPEN_APP` rather than touching `SceShellUI`. Only `/list_hooks` and
  `/list_allocations`, which read the payload's own records, fall back to it.
  To act on the home screen on purpose, name it (`exec=SceShellUI`) - it is
  the console's UI, and stopping or patching it can freeze the system.
- `exec=` takes the first prefix match. A short value (`exec=Sce`) can pick an
  unintended system process. Use `pid=` for anything destructive.
- `pid=0` is the kernel's own process entry. Only
  [`/get_proc_details`](#get_proc_details) handles it on purpose. The SDK's
  kernel helpers read pid 0 as "this process" (the payload), so other routes
  given `pid=0` may act on the payload rather than the kernel, or refuse it.

| Route | Connect | Target lock | Process selector | Platforms |
|---|---|---|---|---|
| [`/get_proc_list`](#get_proc_list) | Yes | No | No | PS4, PS5 |
| [`/get_proc_info`](#get_proc_info) | Yes | No | No (always the running app) | PS4, PS5 |
| [`/get_proc_details`](#get_proc_details) | Yes | No | Yes | PS4, PS5 |
| [`/get_base_address`](#get_base_address) | Yes | No | Yes | PS4, PS5 |
| [`/get_proc_threads`](#get_proc_threads) | Yes | No | Yes | PS4, PS5 |
| [`/get_vm_maps`](#get_vm_maps) | Yes | No | Yes | PS4, PS5 |
| [`/kill_process`](#kill_process) | Yes | No (never waits on it) | Yes, required (no default) | PS4, PS5 |
| [`/suspend_process`](#suspend_process) | Yes | Yes | Yes | PS4, PS5 |
| [`/resume_process`](#resume_process) | Yes | Yes | Yes | PS4, PS5 |

None of the read routes attach to the process: they read the kernel's
records, and the process keeps running.

---

## `/get_proc_list`

Every process on the console.

**Parameters:** none.

**Response:**

| Key | Type | Meaning |
|---|---|---|
| `COUNT` | integer | Number of processes. |
| `LIST[].AID` | integer | App id (0 when the process is not an app). |
| `LIST[].TID` | string | Title id (empty when none). |
| `LIST[].EXEC` | string | Process name. The kernel keeps only 19 characters; a longer name is completed from the process's main thread (named `<name>Main`, or the file name itself for WebKit processes such as `SecureWebProcess.self`) when it has one (`SceGameLiveStreaming`, not `SceGameLiveStreamin`), otherwise it stays cut off. |
| `LIST[].PID` | integer | Process id. |
| `LIST[].PPID` | integer | Parent's pid. |
| `LIST[].THREADS` | integer | Thread count. |
| `LIST[].STATE` | string | `IDLE`, `RUN`, `SLEEP`, `STOP`, `ZOMBIE`, `WAIT`, `LOCK` or `UNKNOWN`. |
| `LIST[].VSIZE` | integer | Virtual size, bytes. |
| `LIST[].RSS_PAGES` | integer | Resident set, in pages. |
| `LIST[].DEBUGGED` | bool | The payload's debugger is attached to it. |

```json
{"RESPONSE": {"COUNT": 2, "LIST": [
  {"AID": 0, "TID": "", "EXEC": "SceSysCore.elf", "PID": 33, "PPID": 1, "THREADS": 41, "STATE": "SLEEP", "VSIZE": 335544320, "RSS_PAGES": 3120, "DEBUGGED": false},
  {"AID": 1610612789, "TID": "CUSA00001", "EXEC": "eboot.bin", "PID": 112, "PPID": 33, "THREADS": 58, "STATE": "RUN", "VSIZE": 6442450944, "RSS_PAGES": 98304, "DEBUGGED": false}
]}}
```

**Errors:** none from the handler (an empty list when the process sysctl
fails).

```sh
curl "http://192.168.1.50:2567/get_proc_list"
```

---

## `/get_proc_info`

The running app: what it is, its version and region, and where its
executable starts. It takes no selector.

**Parameters:** none (`pid=` and the other selectors are ignored).

**Response:** `AID` and `PID` are **strings** here (numbers everywhere else),
and `type` and `icon0` are lowercase keys.

| Key | Type | Meaning |
|---|---|---|
| `AID` | string | App id of the running app. |
| `TID` | string | Title id. The home screen's title id when no game runs or the app is a daemon. |
| `EXEC` | string | Process name. Home screen on PS4: `libSceVsh_aot.sprx` (firmware 5.05 or lower) or `app.exe.sprx`. |
| `PID` | string | Process id. |
| `NAME` | string | Title name from its param file; `"User Interface (UI)"` for the home screen. |
| `VER` | string | App version (`VERSION`; PS5 `masterVersion`). Empty when unknown. |
| `SDK` | string | Required system software as `"MM.mm"` (`"05.05"`). Empty when unknown. |
| `REGION` | string | `USA`, `EUR`, `JAP` or `ASIA`, from the content id prefix. Empty when unknown. |
| `type` | string | `PS4` (`CUSA`), `PS5` (`PPSA`), `PS1`, `PS2` (classic disc serial prefixes), `HOMEBREW` (anything else), or `DAEMON` for the home screen and daemons. |
| `icon0` | string | `/user/appmeta/<TID>/icon0.png`, or empty for the home screen. Fetch it with [`/get_app_icon`](system.md#get_app_icon). |
| `MODULES` | integer | Loaded module count. Games and apps only. |
| `BASE` | string | Base of the executable (module handle 0). Games and apps only. |

For the home screen and daemons, `MODULES` and `BASE` are left out: the home
screen's module list is not read.

```json
{"RESPONSE": {"AID": "1610612789", "TID": "CUSA00001", "EXEC": "eboot.bin", "PID": "112",
  "NAME": "Example Game", "VER": "01.02", "SDK": "05.05", "REGION": "USA",
  "type": "PS4", "icon0": "/user/appmeta/CUSA00001/icon0.png",
  "MODULES": 47, "BASE": "0x400000"}}
```

**Errors:** none from the handler.

```sh
curl "http://192.168.1.50:2567/get_proc_info"
```

---

## `/get_proc_details`

Everything the kernel knows about one process, read without attaching.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `pid` / `exec` / `tid` / `aid` | see [Process selection](#process-selection) | Optional, default the running app | The process. `pid=0` is the kernel process. |

**Response:**

| Key | Type | Meaning |
|---|---|---|
| `PID`, `PPID` | integer | Process and parent ids. |
| `NAME` | string | Process name, completed past 19 characters as in `get_proc_list`. |
| `TID` | string | Title id (empty when none). |
| `CONTENT_ID` | string | Content id of the title, from the kernel's record of the process. Empty when it has none. |
| `AID` | integer | App id. |
| `PATH` | string | Path the executable was loaded from (from the kernel's module list). Only when known. |
| `STATE` | string | As in [`/get_proc_list`](#get_proc_list). |
| `THREADS` | integer | Thread count. |
| `UID` | integer | User id. |
| `FLAGS` | string | Kernel process flags (`ki_flag`), hex. |
| `NICE` | integer | Nice value. |
| `VSIZE` | integer | Virtual size, bytes. |
| `RSS_PAGES` | integer | Resident pages. |
| `RUNTIME_US` | integer | CPU time used, microseconds. |
| `START` | integer | Start time, Unix seconds. |
| `DEBUGGED` | bool | The payload's debugger is attached. |
| `AUTHID` | string | The process's auth id, hex. Not for `pid=0`. |
| `MODULES` | integer | Loaded module count. Not for `pid=0`. |
| `BASE`, `EXECUTABLE` | string | Base and name of the executable (handle 0), when it has a base. Not for `pid=0`. |
| `MAPS` | integer | Number of memory mappings. Not for `pid=0`. |
| `MAPPED` | integer | Total mapped bytes. Not for `pid=0`. |

```json
{"RESPONSE": {"PID": 112, "PPID": 33, "NAME": "eboot.bin", "TID": "CUSA00001",
  "CONTENT_ID": "UP0000-CUSA00001_00-EXAMPLE000000000", "AID": 1610612789,
  "PATH": "/app0/eboot.bin", "STATE": "RUN", "THREADS": 58, "UID": 1, "FLAGS": "0x10004000",
  "NICE": 0, "VSIZE": 6442450944, "RSS_PAGES": 98304, "RUNTIME_US": 812345678, "START": 1766150000,
  "DEBUGGED": false, "AUTHID": "0x3800000000000010", "MODULES": 47, "BASE": "0x400000",
  "EXECUTABLE": "eboot.bin", "MAPS": 612, "MAPPED": 4831838208}}
```

**Errors:** the [selection errors](#process-selection); `NOT_FOUND` (10) when
the process vanished before it could be read.

```sh
curl "http://192.168.1.50:2567/get_proc_details?tid=CUSA00001"
```

---

## `/get_base_address`

Where a module of a process is mapped: by default the executable, or another
module by name.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `pid` / `exec` / `tid` / `aid` | see [Process selection](#process-selection) | Optional, default the running app | The process. |
| `module` | string, case ignored | Optional, default `main` | Module name. An exact name wins, then the first name that starts with it. `main`, `executable`, `eboot` and `eboot.bin` mean the executable (handle 0) whatever its file is called. |

**Response:**

| Key | Type | Meaning |
|---|---|---|
| `PID` | integer | The process. |
| `MODULE` | string | The module's name. |
| `HANDLE` | integer | Module handle (0 for the executable). |
| `BASE` | string | First mapped byte. |
| `END` | string | End of the module's mapped run (only when the memory map could be followed). |
| `SIZE` | integer | `END - BASE` in bytes (only with `END`). |
| `ENTRY` | string | Entry point (only when non-zero). |

The range runs from the base through the adjacent mappings after it, then
through later mappings that carry the module's map name, up to the next
module or a mapping named for something else.

```json
{"RESPONSE": {"PID": 112, "MODULE": "eboot.bin", "HANDLE": 0, "BASE": "0x400000",
  "END": "0x2A54000", "SIZE": 40189952, "ENTRY": "0x401000"}}
```

**Errors:**

| Code | When |
|---|---|
| `INVALID_ARGS` (3) | `pid=0` (`DETAIL` points to [`/get_kern_base`](kernel.md#get_kern_base)). |
| `NOT_FOUND` (10) | No loaded module matches. Also the [selection errors](#process-selection). |

```sh
curl "http://192.168.1.50:2567/get_base_address?exec=eboot.bin&module=libc.prx"
```

---

## `/get_proc_threads`

The threads of a process, from the kernel's records. Works on any process and
never stops it.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `pid` / `exec` / `tid` / `aid` | see [Process selection](#process-selection) | Optional, default the running app | The process. |

**Response:**

| Key | Type | Meaning |
|---|---|---|
| `PID` | integer | The process. |
| `COUNT` | integer | Number of threads. |
| `DETAILED` | bool | Whether the per-thread fields below were available. |
| `THREADS[].ID` | integer | Thread id (LWP id). |
| `THREADS[].NAME` | string | Thread name (empty when unknown). |
| `THREADS[].RUNTIME_US` | integer | CPU time, microseconds. |
| `THREADS[].USER_US`, `THREADS[].SYSTEM_US` | integer | User and system CPU time, microseconds. |
| `THREADS[].STATE`, `PRIORITY`, `PRIORITY_CLASS`, `NICE`, `CPU`, `WAIT` | | Only when `DETAILED`: state name, priority level and class, nice, last CPU, wait channel. |

**PS4 / PS5:** Sony's kernels do not provide per-thread process records, so
on both consoles `DETAILED` is normally `false`. The thread list is then
walked from kernel memory, names come from the thread-name call, and CPU
times from the system-wide CPU usage table (0 for a thread not in it).

```json
{"RESPONSE": {"PID": 112, "COUNT": 2, "DETAILED": false, "THREADS": [
  {"ID": 100512, "NAME": "MainThread", "RUNTIME_US": 51234567, "USER_US": 50111222, "SYSTEM_US": 1123345},
  {"ID": 100513, "NAME": "RenderThread", "RUNTIME_US": 40999000, "USER_US": 40100000, "SYSTEM_US": 899000}
]}}
```

**Errors:** `NOT_FOUND` (10) when no threads could be read; the
[selection errors](#process-selection).

```sh
curl "http://192.168.1.50:2567/get_proc_threads?pid=112"
```

---

## `/get_vm_maps`

The memory map of a process, read from the kernel without attaching.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `pid` / `exec` / `tid` / `aid` | see [Process selection](#process-selection) | Optional, default the running app | The process. |
| `list` | bool | Optional, default `false` | Answer with an ordered array instead of an object keyed by name. |

**Response, default (keyed):** an object with one member per mapping, keyed by
the mapping's name. Unnamed mappings are keyed `"(NoName)<index>"`; a name
seen before gets `"_<index>"` appended. Object order is not guaranteed, so the
address order is lost. Values are **lowercase** hex here.

```json
{"RESPONSE": {
  "executable": {"START": "0x400000", "END": "0x1a00000", "SIZE": "0x1600000", "OFFSET": "0x0", "PROT": 5},
  "executable_1": {"START": "0x1a04000", "END": "0x2a54000", "SIZE": "0x1050000", "OFFSET": "0x0", "PROT": 3},
  "(NoName)2": {"START": "0x2a54000", "END": "0x2a58000", "SIZE": "0x4000", "OFFSET": "0x0", "PROT": 0}
}}
```

**Response, `list=1`:** sorted by address, **uppercase** hex.

| Key | Type | Meaning |
|---|---|---|
| `COUNT` | integer | Number of mappings. |
| `MAPS[].NAME` | string | Mapping name (empty when unnamed). |
| `MAPS[].START`, `END` | string | Address range, hex. |
| `MAPS[].SIZE` | string | `END - START`, hex. |
| `MAPS[].OFFSET` | string | Offset into the backing object, hex. |
| `MAPS[].PROT` | integer | Protection bits: 1 read, 2 write, 4 execute. |

```json
{"RESPONSE": {"COUNT": 2, "MAPS": [
  {"NAME": "executable", "START": "0x400000", "END": "0x1A00000", "SIZE": "0x1600000", "OFFSET": "0x0", "PROT": 5},
  {"NAME": "executable", "START": "0x1A04000", "END": "0x2A54000", "SIZE": "0x1050000", "OFFSET": "0x0", "PROT": 3}
]}}
```

**Errors:** `OPERATION_FAILED` (12) when the map is empty or cannot be read
(`"could not read the memory map of pid <n> from the kernel (the process may
have exited)"`); the [selection errors](#process-selection).

```sh
curl "http://192.168.1.50:2567/get_vm_maps?pid=112&list=1"
```

---

## `/kill_process`

Kills a process (SIGKILL). This is the one process route with **no default**:
a selector is required, so a misspelled parameter never kills the running
game.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `pid` / `exec` / `tid` / `aid` | see [Process selection](#process-selection) | Required | The process. Prefer `pid=`. |

**Behavior:** after the signal is sent, any trace this payload holds on the
process is let go, because a process stopped under ptrace only acts on the
SIGKILL once its tracer releases it: if the debugger is attached to it, the
debugger is shut down (breakpoints restored, detached); otherwise a
[`/suspend_process`](#suspend_process) trace on it is released.

It is built to work on a process that has locked up, the home screen
included (`exec=SceShellUI`):

- It does not take the target lock, so it runs even while another command is
  stuck on the hung process. If the debugger is attached and the lock stays
  busy for 3 seconds, the payload detaches from the process directly.
- It answers only once the process is really gone (or a zombie): it waits up
  to 3 seconds, sends `SIGCONT` in case the process is stopped, and waits
  half a second more.

The system restarts the home screen by itself after it is killed.

**Response:** `"Action completed successfully."` once the process is gone.

**Errors:**

| Code | When |
|---|---|
| `INVALID_ARGS` (3) | No selector given; or the target is pid 0 or the payload itself. |
| `OPERATION_FAILED` (12) | `kill()` was refused (`DETAIL`: `"kill(<pid>, SIGKILL) refused: <errno text>"`). |
| `OPERATION_FAILED` (12) | The signal was sent but the process is still alive after 3.5 seconds. `DETAIL` gives its state, and says when another program traces it (it dies once that tracer detaches). |
| `NOT_FOUND` (10) | The selector matches nothing, or the process exited before the signal (`ESRCH`). |

**Dangers:** Killing the game loses unsaved progress. Killing a system
process (the home screen, a system daemon) can freeze or crash the console.
There is no list of protected processes beyond the kernel and the payload.

```sh
curl "http://192.168.1.50:2567/kill_process?pid=112"
```

---

## `/suspend_process`

Stops a process by attaching to it with ptrace, and keeps it stopped after the
request returns, until [`/resume_process`](#resume_process).

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `pid` / `exec` / `tid` / `aid` | see [Process selection](#process-selection) | Optional, default the running app | The process. |

**Behavior:**

- Only one process is held this way at a time. Suspending another process
  first releases the one already held. Suspending the one already held
  succeeds without doing anything.
- If the payload's debugger is attached to the process, the debugger stops
  it instead (ptrace allows only one tracer).
- Other ptrace commands on the same process (allocation, injection, the
  debugger attaching) reuse this trace.

**Response:** `"Action completed successfully."`

**Errors:**

| Code | When |
|---|---|
| `INVALID_ARGS` (3) | The selected pid is 0 (the kernel). |
| `OPERATION_FAILED` (12) | The attach failed (`DETAIL`: `"could not attach to pid <n> to suspend it: <errno text>"`, plus `"; something else already traces it"` on `EBUSY`), or the debugger traces the process and could not stop it. |
| `NOT_FOUND` (10), `NO_OPEN_APP` (4) | [Selection errors](#process-selection). |
| `TARGET_BUSY` (7) | Another target command held the lock for 10 seconds. |

**Console-safety caveats:**

- While the process is held, the payload is its tracer. If the payload exits
  or crashes before releasing it, the kernel kills the traced process.
  [`/disconnect`](connection.md#disconnect) and
  [`/unload`](connection.md#unload) release it first.
- Without a selector and with no game running, this stops the home screen,
  which freezes the console's UI until it is resumed.
- A process stopped here cannot be killed until the trace is released (see
  [`/kill_process`](#kill_process), which handles it, and
  [`/exit_app`](system.md#exit_app), which does not).

```sh
curl "http://192.168.1.50:2567/suspend_process?pid=112"
```

---

## `/resume_process`

Lets a stopped process run again.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `pid` / `exec` / `tid` / `aid` | see [Process selection](#process-selection) | Optional, default the running app | The process. |

**Behavior:**

- If the payload's debugger is attached to the process, the debugger resumes
  it (and stays attached).
- Otherwise, the [`/suspend_process`](#suspend_process) trace is released if it
  is on this process, and SIGCONT is sent either way (which also lifts a
  job-control stop from another source).

**Response:**

| Key | Type | Meaning |
|---|---|---|
| `PID` | integer | The process. |
| `TRACE_RELEASED` | bool | Not debugged: the suspend trace was on this process and was released. Debugged: the debugger resumed it. |
| `CONTINUED` | bool | Not debugged: SIGCONT was delivered. Debugged: same as `TRACE_RELEASED`. |

A response with both `false` is still a success at the HTTP level; it means
nothing was holding the process and the signal could not be sent.

```json
{"RESPONSE": {"PID": 112, "TRACE_RELEASED": true, "CONTINUED": true}}
```

**Errors:**

| Code | When |
|---|---|
| `INVALID_ARGS` (3) | The selected pid is 0 (the kernel). |
| `NO_OPEN_APP` (4) | [Selection error](#process-selection): no selector and nothing runs. |
| `NOT_FOUND` (10) | The selector matches nothing. |
| `TARGET_BUSY` (7) | Another target command held the lock for 10 seconds. |

```sh
curl "http://192.168.1.50:2567/resume_process?pid=112"
```
