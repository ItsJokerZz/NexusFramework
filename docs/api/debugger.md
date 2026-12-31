# Debugger

A ptrace debugger for one process at a time: software breakpoints, hardware
watchpoints (DR0-DR3), single stepping, thread control, registers and
backtraces. Every stop becomes an event that clients collect by long-polling
[`/debug_events`](#debug_events).

Handlers: `source/commands/debugger.cpp`, `headers/commands/debugger.hpp`.
Routes: `source/http/router.cpp`.

> **Danger.** A debugged process is stopped whenever the debugger needs it
> (every breakpoint hit, every register read while it runs). Stopping a system
> process such as `SceShellUI` freezes the console's menus; the debugger
> refuses it unless named explicitly (see [Attaching](#attaching)). If the
> payload dies while attached, the kernel kills the traced process. Detach (or
> [`/unload`](connection.md#unload)) cleanly.

## Conventions on this page

- Every route accepts `GET` or `POST`; parameters come from the query string,
  a form body or a JSON body. Answers are `{"RESPONSE": <data>}`; errors are
  `{"RESPONSE": {"ERROR": <code>, "MESSAGE": "...", "DETAIL": "..."}}`.
- **Connect**: none of these routes is `OPEN`; a library caller must
  [`/connect`](connection.md#connect) first or gets `NOT_CONNECTED` (1).
- **Target lock**: `TARGET` routes run under the daemon-wide target lock
  (shared with every ptrace-driving command and the debugger's own event
  pump). They wait up to 10 s for it, then answer `TARGET_BUSY` (7).
- **Process selector**: `pid=`, `exec=`, `tid=` or `aid=`, else the running app;
  see [Process selection](processes.md#process-selection). In the debugger the
  selector only matters when a session is started (see
  [Auto-attach](#auto-attach)).

### Number formats

| Format | Accepts | Malformed value |
|---|---|---|
| `u64` | Decimal, or hex with `0x`. A leading `0` is decimal. No sign. | `INVALID_ARGS` (3) naming the parameter. |
| `addr` | Hex digits, `0x` optional. | `INVALID_ARGS` (3) naming the parameter. |
| `int` | Signed decimal, or hex with `0x`. | `INVALID_ARGS` (3) naming the parameter. |
| `bool` | `1`, `true`, `yes`, `on` (any case) are true; any other non-empty value is false. | - |

`signal` values are FreeBSD numbers: `SIGILL` 4, `SIGTRAP` 5, `SIGABRT` 6,
`SIGFPE` 8, `SIGBUS` 10, `SIGSEGV` 11, `SIGSYS` 12, `SIGSTOP` 17.

### Routes

| Route | Connect | Target lock | Auto-attach | Platforms |
|---|---|---|---|---|
| [`/debug_attach`](#debug_attach) | Yes | Yes | (attaches) | PS4, PS5 |
| [`/debug_detach`](#debug_detach) | Yes | Yes | No | PS4, PS5 |
| [`/debug_status`](#debug_status) | Yes | Yes | No | PS4, PS5 |
| [`/debug_events`](#debug_events) | Yes | No | No | PS4, PS5 |
| [`/debug_stop`](#debug_stop) | Yes | Yes | Yes, stays stopped | PS4, PS5 |
| [`/debug_resume`, `/debug_continue`](#debug_resume-debug_continue) | Yes | Yes | Yes | PS4, PS5 |
| [`/debug_step`](#debug_step) | Yes | Yes | Yes, stays stopped | PS4, PS5 |
| [`/debug_threads`](#debug_threads) | Yes | Yes | Yes | PS4, PS5 |
| [`/debug_suspend_thread`, `/debug_resume_thread`](#debug_suspend_thread-debug_resume_thread) | Yes | Yes | Yes | PS4, PS5 |
| [`/debug_get_regs`](#debug_get_regs) | Yes | Yes | Yes | PS4, PS5 |
| [`/debug_set_regs`](#debug_set_regs) | Yes | Yes | Yes | PS4, PS5 |
| [`/debug_get_fpregs`](#debug_get_fpregs) | Yes | Yes | Yes | PS4, PS5 |
| [`/debug_set_fpregs`](#debug_set_fpregs) | Yes | Yes | Yes | PS4, PS5 |
| [`/debug_get_dbregs`](#debug_get_dbregs) | Yes | Yes | Yes | PS4, PS5 |
| [`/debug_set_dbregs`](#debug_set_dbregs) | Yes | Yes | Yes | PS4, PS5 |
| [`/debug_get_segments`, `/debug_set_segments`](#debug_get_segments-debug_set_segments) | Yes | Yes | Yes | PS4, PS5 |
| [`/debug_bp_add`](#debug_bp_add) | Yes | Yes | Yes | PS4, PS5 |
| [`/debug_bp_remove`](#debug_bp_remove) | Yes | Yes | Yes | PS4, PS5 |
| [`/debug_bp_enable`](#debug_bp_enable) | Yes | Yes | Yes | PS4, PS5 |
| [`/debug_bp_list`](#debug_bp_list) | Yes | No | No | PS4, PS5 |
| [`/debug_wp_set`](#debug_wp_set) | Yes | Yes | Yes | PS4, PS5 |
| [`/debug_wp_clear`](#debug_wp_clear) | Yes | Yes | Yes | PS4, PS5 |
| [`/debug_wp_list`](#debug_wp_list) | Yes | Yes | No | PS4, PS5 |
| [`/debug_backtrace`](#debug_backtrace) | Yes | Yes | Yes | PS4, PS5 |
| [`/decode_insn`](#decode_insn) | Yes | No | No (uses the selector directly) | PS4, PS5 |
| [`/assemble`](#assemble) | Yes | No | No (uses the selector directly) | PS4, PS5 |
| [`/debug_dump`](#debug_dump) | Yes | Yes | Yes | PS4, PS5 |
| [`/debug_crash_dumps`](#debug_crash_dumps) | Yes | No | No | PS4, PS5 |

---

## Session model

### States

| `STATE` | Meaning |
|---|---|
| `DETACHED` | No session. `PID` is 0. |
| `RUNNING` | Attached; the process runs. The event pump polls it every 2 ms. |
| `STOPPED` | Attached; the process is stopped. One thread is the *stop thread* (`THREAD`), the one whose stop is being reported. The pump checks a few times a second whether it died (a crashed game is stopped by the system, then killed). |

### Attaching

- [`/debug_attach`](#debug_attach) attaches to the selected process. If a
  `/suspend_process` trace is held on it, the debugger adopts that trace;
  otherwise it attaches with ptrace. A new session pushes an `ATTACHED` event
  and leaves the process running unless `stop=1`.
- Attaching to another process first ends the current session (as
  `/debug_detach` does).
- Attaching again to the process already being debugged changes nothing (with
  `stop=1`, a running process is stopped).
- Refused: the kernel (pid 0), the payload itself, and the home screen. When no
  game runs, "the running app" is `SceShellUI`; the debugger then answers
  `NO_OPEN_APP` unless the process was named (`pid=` or `exec=SceShellUI`).

### Auto-attach

Routes marked "Auto-attach" need no separate attach: with no session they
attach to the selected process exactly like `/debug_attach` (same checks and
errors), leaving it running, except `/debug_stop` and `/debug_step`, which
leave it stopped. **With a session already open, the selector is ignored**:
every debugger route acts on the session's process. Use `/debug_attach` to
switch.

### Stopping for a request

Routes that need the process stopped (registers, threads, watchpoints,
backtrace, breakpoints in pages the kernel copy cannot write) stop a running
process briefly: a `SIGSTOP`, waiting up to 3 s, the work, then a resume. If
something else (a breakpoint, a crash) stops the process before the `SIGSTOP`
does, that event is reported and the process stays stopped. `/debug_step` is
the exception: it needs the process already stopped and answers
`NOT_STOPPED` (9) otherwise.

### Detaching

[`/debug_detach`](#debug_detach), [`/disconnect`](connection.md#disconnect),
[`/unload`](connection.md#unload) and [`/kill_process`](processes.md#kill_process)
on the debugged process all end the session the same way:

1. A running process is stopped.
2. Every breakpoint's original byte is written back.
3. Debug registers are cleared on every thread.
4. Threads suspended with `/debug_suspend_thread` are resumed.
5. The process is detached (it runs). A `SIGSTOP` the debugger sent that was
   never reported gets a `SIGCONT`, so the game is not left stopped.
6. A `DETACHED` event is pushed. Breakpoint and watchpoint definitions are
   deleted.

If the process exited, an `EXITED` event ends the session instead (definitions
also deleted).

### What happens on payload unload

`/unload` detaches as above before the payload exits, so the game keeps
running with no int3 left in it. The event ring, event ids, breakpoints and
watchpoints live only in the payload's memory and are gone afterwards; a client
whose `after` cursor is beyond the new payload's last event id is treated as
starting from 0. If the payload is killed without `/unload` while attached,
the kernel kills the traced process too.

### Other commands and the debugger

- **Memory reads and scans** ([`/read_memory`](memory.md#read_memory),
  [scanning](scanning.md), [`/decode_insn`](#decode_insn)) see the original
  bytes under breakpoints, never `0xCC`.
- **Memory writes** over an armed breakpoint: the written byte becomes the
  breakpoint's new original and the `0xCC` stays.
- **Borrowing** (`/rpc_call`, `/install_shellcode`, `/detour_method`,
  `/remove_detour`, `/install_hooks`, `/uninstall_hooks`, and memory commands
  that attach, such as `/allocate_memory` and `/free_memory`): the command
  reuses the debugger's trace. The process
  is stopped if running, every breakpoint and watchpoint is lifted for the
  duration, then re-armed; the process is resumed if it was running.
- **Yielding** (`/load_elf`, `/unload_elf`, `/load_module`, `/unload_module`,
  and blob `_start`/`_stop`): NineS attaches on its own, so the debugger detaches
  for the duration (keeping its breakpoint and watchpoint definitions, no
  `DETACHED` event) and attaches again afterwards, re-arming everything. A
  process that was running is resumed; one that was stopped gets a `STOPPED`
  event with `REASON` `REATTACHED`. The previous stop's details (stop thread,
  owed signal) and thread suspensions do not survive this. If the re-attach
  fails, a `DETACHED` event with `REASON` `re-attach failed` ends the session.
- **`/suspend_process` / `/resume_process`** on the debugged process stop and
  resume it through the debugger.

---

## Events

Events are kept in a ring of the last 512, shared by all clients, numbered from
1 since the payload started. They survive detach and re-attach.

Every event has:

| Key | Type | Meaning |
|---|---|---|
| `TYPE` | string | See below. |
| `PID` | integer | The debugged process. |
| `ID` | integer | Sequence number. |
| `TIME` | integer | Console monotonic clock, milliseconds. |

Events about a thread also have:

| Key | Type | Meaning |
|---|---|---|
| `THREAD` | integer | Thread (lwp) id. |
| `THREAD_NAME` | string | The thread's name, when known. |
| `PC` | string | `rip`, when the registers could be read. |
| `REGS` | object | All general registers, as in [`/debug_get_regs`](#debug_get_regs), when they could be read. |

| `TYPE` | When | Extra keys | Process afterwards |
|---|---|---|---|
| `ATTACHED` | A new session began. | none (no `THREAD`) | Running, or stopped with `stop=1`. |
| `DETACHED` | The session ended by detach; or the trace was lost while the process lives; or a re-attach after a yield failed. | `REASON` (`"re-attach failed"`) only in the last case | Running, untraced. |
| `EXITED` | The process exited or was killed. | `CODE` (exit status) or `SIGNAL` (killing signal), when known | Gone; session over. |
| `BREAKPOINT` | A `break` or `once` breakpoint was hit. `PC` is the breakpoint address (rewound onto the int3). | `BREAKPOINT` (id), `ADDRESS`, `HITS`, `MODE` | Stopped. |
| `TRACE` | A `trace` breakpoint was hit. | as `BREAKPOINT` | Resumed automatically. |
| `WATCHPOINT` | A `break` or `once` watchpoint fired. | `INDEX` (0-3), `ADDRESS`, `ACCESS`, `LENGTH`, `HITS`, `MODE` | Stopped. |
| `WATCH_TRACE` | A `trace` watchpoint fired. | as `WATCHPOINT` | Resumed automatically. |
| `EXCEPTION` | A fault: `SIGSEGV`, `SIGBUS`, `SIGILL`, `SIGFPE`, `SIGABRT` or `SIGSYS`. | `SIGNAL`; `CODE` (`si_code`) and `FAULT_ADDRESS` when available; `DUMP` (path) or `DUMP_ERROR` with [crash dumps](#debug_crash_dumps) on | Stopped. The signal is handed back on resume unless `signal=0`. |
| `STOPPED` | A `SIGSTOP` the debugger did not send (`SIGNAL` 17); `/debug_stop` (`REASON` `USER`); after a yield (`REASON` `REATTACHED`). | `SIGNAL`, or `REASON` (the last two carry only `PID`, `THREAD`, `REASON`) | Stopped. |
| `SIGNAL` | A `SIGTRAP` that is none of the debugger's (`SIGNAL` 5). | `SIGNAL` | Stopped. |
| `STEP` | A `/debug_step` finished, or a step that timed out finished later. | `STEPS` (instructions completed), `OUTCOME` | Stopped. |

`OUTCOME` values: `STEPPED` (all steps done), `BLOCKED` (the instruction
blocked, typically a syscall waiting on a thread the step holds; the debugger
interrupted it, the instruction runs again on resume), `INTERRUPTED` (something
else stopped the thread, reported as its own event first, e.g. an
`EXCEPTION`).

Signals that belong to the game (timers and the like, anything not listed
above) produce no event: they are passed to their thread and the process keeps
running.

```json
{"TYPE": "BREAKPOINT", "PID": 97, "THREAD": 100153, "THREAD_NAME": "MainThread", "PC": "0x65FC10",
 "REGS": {"RAX": "0x0", "RBX": "0x2A40C00", "...": "...", "RIP": "0x65FC10", "RFLAGS": "0x246", "CS": "0x43", "SS": "0x3B",
          "FS": 19, "GS": 27, "ES": 59, "DS": 59, "TRAPNO": 3, "ERR": 0},
 "BREAKPOINT": 1, "ADDRESS": "0x65FC10", "HITS": 1, "MODE": "BREAK", "ID": 12, "TIME": 8812345}
```

---

## Breakpoints and watchpoints

**Breakpoints** are software: the byte at the address is replaced with `0xCC`
(at most 256). The address must be the first byte of an instruction. Modes:

| `mode=` | Also accepted | On hit |
|---|---|---|
| `break` (default) | `stop` | `BREAKPOINT` event, process stops. |
| `trace` | `log` | `TRACE` event, process continues on its own. Each hit still stops the process for a moment. |
| `once` | `oneshot`, `temp` | `BREAKPOINT` event with `MODE` `ONCE`, process stops, breakpoint deleted. |

On resume or step, a thread sitting on a breakpoint is stepped over it (the
original byte is put back for one instruction with every other thread held),
so the breakpoint stays armed. If the original byte cannot be read through the
kernel copy (execute-only text), it is read through ptrace while the process is
stopped.

A breakpoint can also be made to count only some hits. The others cost the same
short stop but give no event, so keep them off code that runs thousands of
times a second.

- `thread=`: only this thread.
- `condition=`: only when an expression is true (not zero). It can use every
  general register, their 32-bit halves (`EAX`, `R8D`), `THREAD`, decimal or
  `0x` numbers, and memory as `[RDI+8]` (8 bytes) or `byte[..]`, `word[..]`,
  `dword[..]`, `qword[..]`. Operators, loosest first: `||`, `&&`, comparisons
  (`== != < <= > >=`), `|`, `^`, `&`, shifts, `+ -`, `*`, then `! ~ -`. So
  `RAX & 1 == 1` tests the lowest bit. Everything is unsigned 64-bit. Memory
  that cannot be read makes the condition false. At most 256 characters.
- `skip=`: let this many matching hits pass first. They still add to `HITS`.

**Watchpoints** use the CPU debug registers, four slots (`INDEX` 0-3), set on
every thread. Threads created later get them at the next resume.

| `type=` | Also accepted | Fires |
|---|---|---|
| `write` (default) | `w` | After a write to the range. |
| `rw` | `readwrite`, `read`, `access` | After a read or write (x86 has no read-only watch). |
| `exec` | `execute`, `x` | Before the instruction at the address runs. Length is always 1. |

Lengths are 1, 2, 4 or 8 bytes, and the address must be aligned to the length.
Modes are the same as for breakpoints (`WATCHPOINT` / `WATCH_TRACE` events; a
`once` watchpoint frees its slot).

---

## PS4 and PS5 differences

| Area | PS4 | PS5 |
|---|---|---|
| Single-step completion | Only a `SIGTRAP` ends a step. | Any stop after `PT_STEP` that is not a fault or the debugger's own `SIGSTOP` counts as the step finishing (as lib-ptrace treats it). |
| `/debug_set_regs` | The kernel refuses a change to `RFLAGS.RF` (bit 16), so that bit always keeps its live value. | All bits as given. |
| `/debug_get_fpregs` | Adds `YMM_HIGH` (upper halves of `ymm0`-`ymm15`). | No `YMM_HIGH`. |
| Writing an int3 into text the kernel copy refuses | Page protection is lifted in the kernel's map for the write and restored. | The page is made RWX with the kernel's `mprotect` and left so. |
| Home-screen title id (for the attach refusal) | `NPSX20001` | `NPXS40087` |

The debugger switches the payload's credentials to a debugger auth id for its
raw ptrace calls (different value per console); this is internal.

---

## `/debug_attach`

Starts a session on the selected process (see [Attaching](#attaching)).

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `stop` | `bool` | false | Leave the process stopped once attached. |
| `pid`, `exec`, `tid`, `aid` | selector | running app | Target process. |

**Response:** the [status](#debug_status) object.

```json
{"RESPONSE": {"ATTACHED": true, "PID": 97, "STATE": "RUNNING", "BREAKPOINTS": 0, "WATCHPOINTS": 0, "LAST_EVENT": 41}}
```

**Errors:**

| Code | When / `DETAIL` |
|---|---|
| `INVALID_ARGS` (3) | `cannot debug the kernel`; `the payload cannot debug itself`. |
| `NO_OPEN_APP` (4) | `no game is running (the home screen's UI is only debugged when named: pid= or exec=SceShellUI)`; or no app at all. |
| `NOT_FOUND` (10) | Selector matches nothing. |
| `OPERATION_FAILED` (12) | `ptrace attach to <pid> failed (errno <n>)` (another tracer, or the process is gone); re-attach with `stop=1`: `the process exited` / `the process did not stop in time`. |
| `TARGET_BUSY` (7) | Lock timeout. |

These attach errors apply to every auto-attaching route too.

```sh
curl "http://192.168.1.50:2567/debug_attach?pid=97&stop=1"
```

---

## `/debug_detach`

Ends the session (see [Detaching](#detaching)). Succeeds when not attached too.

**Parameters:** none.

**Response:** the status object, now detached.

```json
{"RESPONSE": {"ATTACHED": false, "PID": 0, "STATE": "DETACHED", "BREAKPOINTS": 0, "WATCHPOINTS": 0, "LAST_EVENT": 57}}
```

**Errors:** `TARGET_BUSY` (7).

```sh
curl "http://192.168.1.50:2567/debug_detach"
```

---

## `/debug_status`

The session's state. Does not attach.

**Parameters:** none.

**Response:**

| Key | Type | Meaning |
|---|---|---|
| `ATTACHED` | bool | A session exists. |
| `PID` | integer | Debugged process (0 when detached). |
| `STATE` | string | `DETACHED`, `RUNNING` or `STOPPED`. |
| `THREAD` | integer | Stopped only: the stop thread. |
| `SIGNAL` | integer | Stopped only: the signal the stop thread will get on resume (0 for none). |
| `PC` | string | Stopped only: the stop thread's `rip`, when readable. |
| `BREAKPOINTS` | integer | Breakpoints defined. |
| `WATCHPOINTS` | integer | Watchpoint slots in use. |
| `CRASH_DUMPS` | bool | [Crash dumps](#debug_crash_dumps) are on. |
| `LAST_EVENT` | integer | Id of the newest event (0 when none). |

```json
{"RESPONSE": {"ATTACHED": true, "PID": 97, "STATE": "STOPPED", "THREAD": 100153, "SIGNAL": 0, "PC": "0x65FC10", "BREAKPOINTS": 1, "WATCHPOINTS": 0, "LAST_EVENT": 12}}
```

**Errors:** `TARGET_BUSY` (7).

```sh
curl "http://192.168.1.50:2567/debug_status"
```

---

## `/debug_events`

Long-polls the event ring. Not under the target lock, and works without a
session (old events stay in the ring).

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `after` | `u64` | 0 | Return events with an id above this (pass the last `NEXT`). A value above the newest id (payload restarted) counts as 0. |
| `wait` | `u64` | 0 | Milliseconds to wait for an event when there is none yet; at most 20000. Checked every 10 ms. |
| `max` | `u64` | 64 | Most events to return, clamped to 1..512. |

**Response:**

| Key | Type | Meaning |
|---|---|---|
| `EVENTS` | array | Events in id order, oldest first. Empty when the wait ran out. |
| `NEXT` | integer | Pass as `after` next time: the last returned id, or `after` when none. |
| `OLDEST` | integer | Id of the oldest event still in the ring (newest + 1 when the ring is empty). |
| `MISSED` | bool | `after` was non-zero and events after it have already been dropped from the ring. |
| `STATE` | string | Current state. |
| `PID` | integer | Debugged process (0 when detached). |

```json
{"RESPONSE": {"EVENTS": [{"TYPE": "EXCEPTION", "PID": 97, "THREAD": 100160, "PC": "0x7A01C4", "REGS": {"RAX": "0x0", "...": "..."}, "SIGNAL": 11, "CODE": 1, "FAULT_ADDRESS": "0x0", "ID": 13, "TIME": 8815002}], "NEXT": 13, "OLDEST": 1, "MISSED": false, "STATE": "STOPPED", "PID": 97}}
```

**Errors:** none from the handler.

**Notes:** Each long poll occupies one of the payload's connection workers
for up to `wait` ms. The poll ends early when the payload unloads.

```sh
curl "http://192.168.1.50:2567/debug_events?after=12&wait=15000"
```

---

## `/debug_stop`

Stops the process (auto-attaches, leaving it stopped).

**Parameters:** selector (auto-attach only).

**Behavior:** a running process gets a `SIGSTOP` and the debugger waits up to
3 s. If that stop is the debugger's, a `STOPPED` event with `REASON` `USER` is
pushed; if a breakpoint or a crash got there first, that event is the one
reported. An already stopped process is left as it is (no event).

**Response:** the status object plus `REGS` (the stop thread's registers).

```json
{"RESPONSE": {"ATTACHED": true, "PID": 97, "STATE": "STOPPED", "THREAD": 100153, "SIGNAL": 0, "PC": "0x80A1B2C4", "BREAKPOINTS": 0, "WATCHPOINTS": 0, "LAST_EVENT": 14, "REGS": {"RAX": "0x4", "...": "..."}}}
```

**Errors:** `OPERATION_FAILED` (12) `the process exited` / `the process did
not stop in time`; attach errors; `TARGET_BUSY` (7).

```sh
curl "http://192.168.1.50:2567/debug_stop?pid=97"
```

---

## `/debug_resume`, `/debug_continue`

Two names for the same handler: lets a stopped process run.

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `signal` | `int` | -1 | Signal handed to the stop thread: -1 (or any negative) keeps the one it owes (after an `EXCEPTION`, the fault); 0 suppresses it; 1-127 sends that one. |
| `pid`, `exec`, `tid`, `aid` | selector | | Auto-attach only. |

**Behavior:** every thread sitting on a breakpoint or execute watchpoint is
stepped off it first, then the whole process continues, each owed signal going
to its own thread. If one of those steps runs into something reportable (a
fault, another breakpoint), that is reported and the process stays stopped
(check `STATE`). A running process is left alone.

**Response:** the status object.

```json
{"RESPONSE": {"ATTACHED": true, "PID": 97, "STATE": "RUNNING", "BREAKPOINTS": 1, "WATCHPOINTS": 0, "LAST_EVENT": 14}}
```

**Errors:** `INVALID_ARGS` (3) `signal out of range` (above 127);
`OPERATION_FAILED` (12) `PT_CONTINUE failed (...)`, with the reason
(`the process exited`, `the kernel gave no reason; ...`, or an errno text);
attach errors; `TARGET_BUSY` (7).

**Notes:** Resuming after an `EXCEPTION` without `signal=0` delivers the fault,
so the game crashes as it would have. Fixing the cause first (registers,
memory) and passing `signal=0` lets it continue.

```sh
curl "http://192.168.1.50:2567/debug_resume?signal=0"
```

---

## `/debug_step`

Single-steps one thread.

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `thread` | `u64` | stop thread (else the first thread) | Thread to step. |
| `count` | `u64` | 1 | Instructions to step, clamped to 1..10000. Only for `into`. |
| `mode` | name | `into` | `into`, `over` or `out` (below). |
| `wait` | `u64` | 1000 | `over` and `out`: how long to wait for the end, in milliseconds, up to 10000. |
| `pid`, `exec`, `tid`, `aid` | selector | | Auto-attach only (leaves the process stopped). |

**Behavior:** for each instruction, every other thread is held (except ones
you suspended), the thread is stepped (over a breakpoint or execute watchpoint
it sits on, transparently), and the debugger waits up to 1.5 s. If the
instruction blocks, the process gets a `SIGSTOP` (up to 3 s more) and the step
ends with `OUTCOME` `BLOCKED`. If not even that stop comes, the request fails
and the process is left running with the other threads still held; its next
stop ends the step with a `STEP` event. A step that stops for another reason
(a fault) ends with `INTERRUPTED`, that stop being reported as its own event.
Stepping over a faulting instruction drops the fault the thread owed.

`mode=over` runs a `call` (or a `rep` string instruction) to its end and stops
after it; anything else is a normal step. `mode=out` runs until the current
function returns. Both let the whole process run and stop only for this thread
in this frame, so another thread or a deeper recursive call going past the
same place does not end the step. `out` finds the caller through the frame
pointer, or the stack at the very start and end of a function; code without
frame pointers answers `no caller found`, or can land a frame too far out.

If it takes longer than `wait`, the answer is `OUTCOME` `RUNNING` with the
`TARGET` address, and a `STEP` event follows when the thread gets there.
Anything else that stops the process first ends it with `INTERRUPTED`; resuming
or stepping again cancels it.

**Response:** the `STEP` event (without `ID` and `TIME`; the copy in the event
ring has them). When the process exits during the step:
`{"OUTCOME": "EXITED", "STEPS": <n>}` (and an `EXITED` event).

```json
{"RESPONSE": {"TYPE": "STEP", "PID": 97, "THREAD": 100153, "PC": "0x65FC14", "REGS": {"RAX": "0x0", "...": "..."}, "STEPS": 1, "OUTCOME": "STEPPED"}}
```

**Errors:**

| Code | When / `DETAIL` |
|---|---|
| `NOT_STOPPED` (9) | The process is running. Stop it first. |
| `OPERATION_FAILED` (12) | `could not read registers ...`; `PT_STEP failed ...`; `the step did not finish and the process did not stop within 4 s (after <n> steps); it runs until it stops, which ends the step with a STEP event`. |
| others | Attach errors; `TARGET_BUSY` (7). |

```sh
curl "http://192.168.1.50:2567/debug_step?thread=100153&count=5"
```

---

## `/debug_threads`

Lists the process's threads. Stops a running process briefly.

**Parameters:** selector (auto-attach only).

**Response:**

| Key | Type | Meaning |
|---|---|---|
| `PID` | integer | Process. |
| `COUNT` | integer | Threads. |
| `THREADS` | array | Per thread: `ID`, `SUSPENDED` (by `/debug_suspend_thread`), `STOP_THREAD`; when the kernel's thread list has it: `NAME`, `PRIORITY`, `WAIT` (wait channel), `RUNTIME_US`; when readable: `PC`, `SP`. |

```json
{"RESPONSE": {"PID": 97, "COUNT": 2, "THREADS": [{"ID": 100153, "SUSPENDED": false, "STOP_THREAD": true, "NAME": "MainThread", "PRIORITY": 700, "WAIT": "", "RUNTIME_US": 81234567, "PC": "0x65FC10", "SP": "0x7EFFFC80"}, {"ID": 100160, "SUSPENDED": false, "STOP_THREAD": false, "NAME": "RenderThread", "PRIORITY": 700, "WAIT": "condvar", "RUNTIME_US": 40211876, "PC": "0x80A1B2C4", "SP": "0x7EDFF9A0"}]}}
```

**Errors:** `OPERATION_FAILED` (12) `could not stop the process to list its
threads`; attach errors; `TARGET_BUSY` (7).

```sh
curl "http://192.168.1.50:2567/debug_threads"
```

---

## `/debug_suspend_thread`, `/debug_resume_thread`

Holds one thread back (or releases it) while the rest of the process runs.
A suspended thread stays suspended across resumes and steps, and is released
on detach.

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `thread` | `u64` | required, non-zero | Thread id. |
| `pid`, `exec`, `tid`, `aid` | selector | | Auto-attach only. |

**Response:**

```json
{"RESPONSE": {"THREAD": 100160, "SUSPENDED": true}}
```

**Errors:** `INVALID_ARGS` (3) `thread= is required`; `OPERATION_FAILED` (12)
`PT_SUSPEND failed ...` / `PT_RESUME failed ...` (for example `thread <n> is
not in the process any more`); attach errors; `TARGET_BUSY` (7).

```sh
curl "http://192.168.1.50:2567/debug_suspend_thread?thread=100160"
```

---

## `/debug_get_regs`

A thread's general registers. Stops a running process briefly.

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `thread` | `u64` | stop thread (else the first thread) | Thread. |
| `pid`, `exec`, `tid`, `aid` | selector | | Auto-attach only. |

**Response:** `THREAD` and `REGS`. In `REGS`, `RAX` `RBX` `RCX` `RDX` `RSI`
`RDI` `RBP` `RSP` `R8`-`R15` `RIP` `RFLAGS` `CS` `SS` are hex strings; `FS`
`GS` `ES` `DS` `TRAPNO` `ERR` are integers.

```json
{"RESPONSE": {"THREAD": 100153, "REGS": {"RAX": "0x0", "RBX": "0x2A40C00", "RCX": "0x1", "RDX": "0x7EFFFD10", "RSI": "0x9E3A2200", "RDI": "0x1F", "RBP": "0x7EFFFCB0", "RSP": "0x7EFFFC80", "R8": "0x0", "R9": "0x0", "R10": "0x0", "R11": "0x246", "R12": "0x0", "R13": "0x0", "R14": "0x0", "R15": "0x0", "RIP": "0x65FC10", "RFLAGS": "0x246", "CS": "0x43", "SS": "0x3B", "FS": 19, "GS": 27, "ES": 59, "DS": 59, "TRAPNO": 3, "ERR": 0}}}
```

**Errors:** `OPERATION_FAILED` (12) `PT_GETREGS failed ...`; attach errors;
`TARGET_BUSY` (7).

```sh
curl "http://192.168.1.50:2567/debug_get_regs?thread=100153"
```

---

## `/debug_set_regs`

Changes a thread's general registers. Stops a running process briefly.

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `thread` | `u64` | stop thread (else the first thread) | Thread. |
| `RAX` ... `R15`, `RIP`, `RFLAGS`, `CS`, `SS` | `u64` | unchanged | New values. The names are **upper case** and case-sensitive (`rax=` is ignored). Only these 20 registers are writable. |
| `pid`, `exec`, `tid`, `aid` | selector | | Auto-attach only. |

Values are checked before the process is touched; a malformed one fails the
request.

**Response:** `THREAD`, `CHANGED` (number of registers given) and `REGS`
(after the write). With no register given, nothing is written and the current
registers come back.

```json
{"RESPONSE": {"THREAD": 100153, "CHANGED": 2, "REGS": {"RAX": "0x1", "...": "...", "RIP": "0x65FC2A"}}}
```

**Errors:** `INVALID_ARGS` (3) `bad value for <REG>`; `OPERATION_FAILED` (12)
`PT_SETREGS failed ...`; attach errors; `TARGET_BUSY` (7).

**PS4/PS5:** on the PS4 the `RF` bit (0x10000) of `RFLAGS` keeps its live value.

**Notes:** Moving `RIP` of a thread parked on a breakpoint cancels the
step-over for it. A wrong `RIP` or `RSP` crashes the game on resume.

```sh
curl "http://192.168.1.50:2567/debug_set_regs?thread=100153&RAX=0x1&RIP=0x65FC2A"
```

---

## `/debug_get_fpregs`

A thread's x87/SSE state (FXSAVE layout). Stops a running process briefly.

**Parameters:** `thread` (`u64`, default the stop thread), selector
(auto-attach only).

**Response:**

| Key | Type | Meaning |
|---|---|---|
| `THREAD` | integer | Thread. |
| `FCW`, `FSW` | string | x87 control and status words. |
| `FTW` | string | Abridged x87 tag byte. |
| `MXCSR` | string | SSE control/status. |
| `ST` | array | `st0`-`st7`, each an 80-bit value as one hex number (`0x` + 20 digits, most significant first). |
| `XMM` | array | `xmm0`-`xmm15`, each `0x` + 32 hex digits. |
| `YMM_HIGH` | array | Upper 128 bits of `ymm0`-`ymm15`, same format. On the PS5 they are read from the kernel's save area of the thread and left out when that cannot be confirmed. |
| `RAW` | string | Only with `raw=1`: the save area as it is, 512 or 832 bytes of hex. |

```json
{"RESPONSE": {"THREAD": 100153, "FCW": "0x37F", "FSW": "0x0", "FTW": "0x0", "MXCSR": "0x1F80", "ST": ["0x00000000000000000000", "..."], "XMM": ["0x00000000000000003FF8000000000000", "..."]}}
```

**Errors:** `OPERATION_FAILED` (12) `PT_GETFPREGS failed ...`; attach errors;
`TARGET_BUSY` (7).

```sh
curl "http://192.168.1.50:2567/debug_get_fpregs"
```

---

## `/debug_set_fpregs`

Changes a thread's x87, SSE and AVX registers. Stops a running process briefly.

**Parameters:** at least one of these, each as one hex number like the ones
[`/debug_get_fpregs`](#debug_get_fpregs) answers (shorter ones are filled up
with zeros in front):

| Name | Meaning |
|---|---|
| `FCW`, `FSW`, `FTW`, `MXCSR` | Control, status and tag. |
| `ST0`-`ST7` | 80-bit values. |
| `XMM0`-`XMM15` | 128-bit values. |
| `YMM_HIGH0`-`YMM_HIGH15` | The upper 128 bits of a YMM register. |
| `YMM0`-`YMM15` | All 256 bits of one. |
| `raw_data` | The whole save area, 512 bytes, or 832 with the YMM halves. Applied before the others. |
| `thread` | Default the stop thread. |

**Response:** as `/debug_get_fpregs`, read back after the change.

**Errors:** `INVALID_ARGS` (3) for a value that is not hex or too long;
`OPERATION_FAILED` (12) when the thread has no confirmed place for the upper YMM
halves (set the XMM registers instead), or the write failed; attach errors.

```sh
curl "http://192.168.1.50:2567/debug_set_fpregs?XMM0=0x3F800000"
```

---

## `/debug_get_dbregs`

A thread's debug registers as the CPU has them. Stops a running process
briefly.

**Parameters:** `thread` (`u64`, default the stop thread), selector
(auto-attach only).

**Response:** `THREAD`, and `DR0`-`DR3`, `DR6`, `DR7` as hex strings.

```json
{"RESPONSE": {"THREAD": 100153, "DR0": "0x2A40C18", "DR1": "0x0", "DR2": "0x0", "DR3": "0x0", "DR6": "0x0", "DR7": "0xD0001"}}
```

**Errors:** `OPERATION_FAILED` (12) `PT_GETDBREGS failed ...`; attach errors;
`TARGET_BUSY` (7).

```sh
curl "http://192.168.1.50:2567/debug_get_dbregs"
```

---

## `/debug_set_dbregs`

Sets the debug registers directly. They are the same four slots
[`/debug_wp_set`](#debug_wp_set) uses, so what is set here shows up in
[`/debug_wp_list`](#debug_wp_list), applies to every thread, and is taken away on
detach.

**Parameters:** at least one of `DR0`, `DR1`, `DR2`, `DR3` (addresses) and `DR7`
(which slots are on, and their kind and length); the ones left out keep their
value. Or `raw_data`, 64 to 128 bytes of hex. `thread` only chooses whose
registers the answer shows.

**Response:** as [`/debug_get_dbregs`](#debug_get_dbregs).

**Errors:** `INVALID_ARGS` (3) for an I/O watch, a kernel address, or an address
that is not aligned to its length; `OPERATION_FAILED` (12), with the old
watchpoints put back; attach errors.

```sh
curl "http://192.168.1.50:2567/debug_set_dbregs?DR0=0x2A40C18&DR7=0xD0001"
```

---

## `/debug_get_segments`, `/debug_set_segments`

A thread's FS and GS base (FS holds its thread-local storage). Stops a running
process briefly.

**Parameters:** `thread` (default the stop thread). To set: `FS_BASE`, `GS_BASE`
or both, hex.

**Response:** `{"RESPONSE": {"THREAD": 100153, "FS_BASE": "0x8806E8D00", "GS_BASE": "0x0"}}`

**Errors:** `INVALID_ARGS` (3) without a value to set; `OPERATION_FAILED` (12)
when the values could not be confirmed in the kernel, in which case nothing is
written; attach errors.

A wrong FS base crashes the thread at its next access to thread-local storage.

```sh
curl "http://192.168.1.50:2567/debug_get_segments"
```

---

## `/debug_bp_add`

Adds a breakpoint (or updates the one at that address).

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `address` | `addr` | required, non-zero | Instruction address. Hex even without `0x`. |
| `mode` | name | `break` | `break`, `trace` or `once` (see [Breakpoints and watchpoints](#breakpoints-and-watchpoints)). |
| `enabled` | `bool` | true | Arm it now. A disabled breakpoint is defined but not planted. |
| `condition` | text | none | Stop only when this is true (see [Breakpoints and watchpoints](#breakpoints-and-watchpoints)). |
| `thread` | `u64` | any | Stop only for this thread. |
| `skip` | `u64` | 0 | Matching hits to let pass first. |
| `pid`, `exec`, `tid`, `aid` | selector | | Auto-attach only. |

**Behavior:** a breakpoint already at the address keeps its id: its mode,
condition, thread and skip are replaced (left out means none), and `enabled=1` enables it (`enabled=0` does not disable an existing
one; use `/debug_bp_enable`). The int3 is written while the process runs when
the kernel copy allows it; otherwise the process is stopped briefly for the
write. On failure the table is left as it was.

**Response:**

| Key | Type | Meaning |
|---|---|---|
| `ID` | integer | Breakpoint id (counts up from 1 for the payload's lifetime). |
| `ADDRESS` | string | Address. |
| `ENABLED` | bool | Defined as enabled. |
| `ARMED` | bool | The int3 is in memory now. |
| `ORIGINAL` | string | The original byte (valid once armed). |
| `MODE` | string | `BREAK`, `TRACE` or `ONCE`. |
| `HITS` | integer | Hits so far. |
| `CONDITION`, `THREAD`, `SKIP` | string, integer, integer | Only when set. `SKIP` counts down. |

```json
{"RESPONSE": {"ID": 1, "ADDRESS": "0x65FC10", "ENABLED": true, "ARMED": true, "ORIGINAL": "0x48", "MODE": "BREAK", "HITS": 0}}
```

**Errors:** `INVALID_ARGS` (3) `address= is required`, `mode must be break,
trace or once` or `condition=: ...` with what is wrong and where;
`LIMIT_REACHED` (11) with 256 breakpoints defined;
`OPERATION_FAILED` (12) `could not plant int3 at 0x...`; attach errors;
`TARGET_BUSY` (7).

**Notes:** An address in the middle of an instruction corrupts it and crashes
the game.

```sh
curl "http://192.168.1.50:2567/debug_bp_add?address=0x65FC10&mode=trace"
```

---

## `/debug_bp_remove`

Removes breakpoints, writing their original bytes back.

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `id` | `u64` | | Remove the breakpoint with this id. |
| `address` | `addr` | | Remove the breakpoint at this address. |
| `all` | `bool` | false | Remove every breakpoint. |
| `pid`, `exec`, `tid`, `aid` | selector | | Auto-attach only. |

At least one of them is required; a breakpoint matching any given one is
removed.

**Response:**

```json
{"RESPONSE": {"REMOVED": 1}}
```

**Errors:** `INVALID_ARGS` (3) `give id=, address= or all=1`; `NOT_FOUND` (10)
nothing matches (also `all=1` with no breakpoints); `OPERATION_FAILED` (12)
`some breakpoints could not be lifted` (the ones that could were removed);
attach errors; `TARGET_BUSY` (7).

```sh
curl "http://192.168.1.50:2567/debug_bp_remove?id=1"
```

---

## `/debug_bp_enable`

Arms or disarms a breakpoint without deleting it.

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `id` | `u64` | required | Breakpoint id. |
| `enable` | `bool` | true | `0` disarms it. |
| `pid`, `exec`, `tid`, `aid` | selector | | Auto-attach only. |

**Response:** the breakpoint, as in `/debug_bp_add`.

```json
{"RESPONSE": {"ID": 1, "ADDRESS": "0x65FC10", "ENABLED": false, "ARMED": false, "ORIGINAL": "0x48", "MODE": "BREAK", "HITS": 3}}
```

**Errors:** `INVALID_ARGS` (3) `id= is required`; `NOT_FOUND` (10);
`OPERATION_FAILED` (12) `could not patch 0x...` (the previous state is kept);
attach errors; `TARGET_BUSY` (7).

```sh
curl "http://192.168.1.50:2567/debug_bp_enable?id=1&enable=0"
```

---

## `/debug_bp_list`

Lists the breakpoints. Not under the target lock; does not attach (empty when
detached, since detach deletes them).

**Parameters:** none.

**Response:** `COUNT` and `LIST` (breakpoint objects as in `/debug_bp_add`).

```json
{"RESPONSE": {"COUNT": 1, "LIST": [{"ID": 1, "ADDRESS": "0x65FC10", "ENABLED": true, "ARMED": true, "ORIGINAL": "0x48", "MODE": "TRACE", "HITS": 42}]}}
```

**Errors:** none from the handler.

```sh
curl "http://192.168.1.50:2567/debug_bp_list"
```

---

## `/debug_wp_set`

Watches memory. Stops a running process briefly. A watch is either a hardware
watchpoint or a [page watch](#page-watches); there are four slots in all.

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `index` | `int` | first free slot | Slot 0-3. An index in use is overwritten. Negative means "first free". |
| `address` | `addr` | required, non-zero | Address to watch. |
| `type` | name | `write` | `write`, `rw` or `exec`. |
| `length` | `u64` | 4 | Hardware: 1, 2, 4 or 8 bytes, and `address` must be a multiple of it. Page: 1 to 65536 bytes anywhere. Forced to 1 for `exec`. |
| `method` | name | `auto` | `hardware`, `page`, or `auto`: hardware when it fits and the firmware has it, else page. |
| `mode` | name | `break` | `break`, `trace` or `once`. |
| `pid`, `exec`, `tid`, `aid` | selector | | Auto-attach only. |

**Response:**

| Key | Type | Meaning |
|---|---|---|
| `INDEX` | integer | Slot. |
| `USED` | bool | Slot in use. |
| `ADDRESS` | string | Address. |
| `LENGTH` | integer | Bytes. |
| `ACCESS` | string | `WRITE`, `READWRITE` or `EXECUTE`. |
| `MODE` | string | `BREAK`, `TRACE` or `ONCE`. |
| `METHOD` | string | `hardware` or `page`. |
| `HITS` | integer | Hits so far. |

```json
{"RESPONSE": {"INDEX": 0, "USED": true, "ADDRESS": "0x2A40C18", "LENGTH": 4, "ACCESS": "WRITE", "MODE": "BREAK", "METHOD": "hardware", "HITS": 0}}
```

**Errors:** `INVALID_ARGS` (3) `index must be 0-3`, `address= is required`,
`type must be exec, write or rw`, `mode must be break, trace or once`,
`method must be auto, page or hardware`, or a length or address the method cannot
watch;
`LIMIT_REACHED` (11) `all four debug registers are in use`;
`OPERATION_FAILED` (12) `PT_SETDBREGS failed ...` (the slot is restored);
attach errors; `TARGET_BUSY` (7).

```sh
curl "http://192.168.1.50:2567/debug_wp_set?address=0x2A40C18&type=write&length=4"
```

---

### Page watches

A page watch takes away access to the 16 KB pages holding the watched bytes and
looks at every fault. Accesses beside the watched bytes are let through and not
reported. It works without debug registers and covers up to 64 KB, but:

- it is slower the more the game uses those pages;
- a system call handed a buffer in a watched page fails with `EFAULT`, since the
  kernel is refused as well; a game may not expect that;
- pages watched with `rw` cannot be read by the memory viewer meanwhile;
- accesses made while the debugger steps a thread are not checked.

---

## `/debug_wp_clear`

Frees watchpoint slots. Stops a running process briefly.

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `index` | `int` | | Slot 0-3 to clear. |
| `all` | `bool` | false | Clear all four. |
| `pid`, `exec`, `tid`, `aid` | selector | | Auto-attach only. |

**Response:**

```json
{"RESPONSE": "Action completed successfully."}
```

**Errors:** `INVALID_ARGS` (3) `give index=0-3 or all=1`; `OPERATION_FAILED`
(12) `PT_SETDBREGS failed ...`; attach errors; `TARGET_BUSY` (7).

```sh
curl "http://192.168.1.50:2567/debug_wp_clear?all=1"
```

---

## `/debug_wp_list`

The four watchpoint slots. Does not attach.

**Parameters:** none.

**Response:** `COUNT` (always 4) and `LIST`, one object per slot as in
`/debug_wp_set`. An unused slot reads `USED` false, `ADDRESS` `0x0`,
`LENGTH` 1, `ACCESS` `WRITE`, `MODE` `BREAK`.

```json
{"RESPONSE": {"COUNT": 4, "LIST": [{"INDEX": 0, "USED": true, "ADDRESS": "0x2A40C18", "LENGTH": 4, "ACCESS": "WRITE", "MODE": "BREAK", "HITS": 2}, {"INDEX": 1, "USED": false, "ADDRESS": "0x0", "LENGTH": 1, "ACCESS": "WRITE", "MODE": "BREAK", "HITS": 0}, {"...": "..."}]}}
```

**Errors:** `TARGET_BUSY` (7).

```sh
curl "http://192.168.1.50:2567/debug_wp_list"
```

---

## `/debug_backtrace`

A thread's call stack by the frame-pointer chain. Stops a running process
briefly.

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `thread` | `u64` | stop thread (else the first thread) | Thread. |
| `max` | `u64` | 32 | Caller frames to follow, clamped to 1..128. |
| `data` | `bool` | false | Also give each frame's stack contents and the code around its address. |
| `pid`, `exec`, `tid`, `aid` | selector | | Auto-attach only. |

**Behavior:** the first frame is where the thread is (`PC`, `SP`, `FP`).
Each further frame is read from `[FP]` (caller's `RBP`) and `[FP+8]` (return
address). The walk stops at a zero or misaligned frame pointer, an unreadable
frame, a zero return address, or a frame pointer that does not move up the
stack. Code built without frame pointers ends the chain early or gives wrong
callers.

**Response:** `THREAD` and `FRAMES`, each `{PC, SP, FP}`. With `data=1` also
`LOCALS` (the bytes from `SP` to `FP`, hex, for frames up to 4 KB) and
`CODE_ADDRESS` with `CODE` (the bytes around `PC`).

```json
{"RESPONSE": {"THREAD": 100153, "FRAMES": [{"PC": "0x65FC10", "SP": "0x7EFFFC80", "FP": "0x7EFFFCB0"}, {"PC": "0x4A21F5", "SP": "0x7EFFFCC0", "FP": "0x7EFFFD00"}, {"PC": "0x4013C8", "SP": "0x7EFFFD10", "FP": "0x7EFFFD60"}]}}
```

**Errors:** `OPERATION_FAILED` (12) `PT_GETREGS failed ...`; attach errors;
`TARGET_BUSY` (7).

```sh
curl "http://192.168.1.50:2567/debug_backtrace?max=16"
```

---

## `/decode_insn`

Disassembles instructions, from a process or from bytes you give. Needs no
debugger session and does not attach; reads through the kernel, seeing original
bytes under breakpoints.

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `address` | `addr` | required, non-zero | First instruction. With `bytes`, only the address they are shown at (default 0). |
| `count` | `u64` | 1 (all with `bytes`) | Instructions, clamped to 1..1024. |
| `bytes` | hex bytes | | Disassemble these instead of reading a process. |
| `pid`, `exec`, `tid`, `aid` | selector | running app | Process to read (used directly, not the debugger session). |

**Response:** `COUNT` and `LIST`. Each item:

| Key | Type | Meaning |
|---|---|---|
| `ADDRESS` | string | Instruction address. |
| `LENGTH` | integer | Bytes. |
| `BYTES` | string | The bytes, hex, no prefix. |
| `TEXT` | string | The instruction in Intel syntax. |
| `KIND` | string | `call`, `ret`, `jump`, `syscall`, `int3`, else `op`. |
| `TARGET` | string | For relative branches and calls: the destination. |
| `MEMORY` | string | For an operand relative to `RIP` or at a fixed address: the address. |
| `READS`, `WRITES` | bool | Only when true: the instruction reads or writes memory. |
| `ERROR` | bool | Only on an item that could not be decoded; it is the last item. |

```json
{"RESPONSE": {"COUNT": 3, "LIST": [{"ADDRESS": "0x65FC10", "LENGTH": 4, "BYTES": "4883EC28", "TEXT": "sub rsp, 0x28", "KIND": "op"}, {"ADDRESS": "0x65FC14", "LENGTH": 5, "BYTES": "E8D7A3FFFF", "TEXT": "call 0x659FF0", "KIND": "call", "TARGET": "0x659FF0"}, {"ADDRESS": "0x65FC19", "LENGTH": 1, "BYTES": "C3", "TEXT": "ret", "KIND": "ret"}]}}
```

**Errors:** `INVALID_ARGS` (3) `address= is required`, `bytes= is not hex`;
`OPERATION_FAILED` (12) when nothing in the range could be read; selector
errors.

**Notes:** Unmapped bytes inside the range read as zeros, so instructions past
the end of a mapping decode as garbage.

```sh
curl "http://192.168.1.50:2567/decode_insn?pid=97&address=0x65FC10&count=3"
curl "http://192.168.1.50:2567/decode_insn?bytes=4883EC28C3"
```

---

## `/assemble`

Turns assembly text into machine code, and writes it when asked. Needs no
debugger session.

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `text` | string | required | Intel syntax, one instruction per line or split with `;`. Labels work. At most 256 KB. |
| `address` | `addr` | 0 | Where the code will run, for jumps and calls to fixed addresses. Required with `write=1`. |
| `write` | `bool` | false | Also write the code to `address` in the process, as [`/write_memory`](memory.md#write_memory) does. |
| `pid`, `exec`, `tid`, `aid` | selector | running app | Process to write to. |

**Response:** `ADDRESS`, `LENGTH` (bytes), `COUNT` (instructions), `BYTES`
(hex) and `WRITTEN`.

```json
{"RESPONSE": {"ADDRESS": "0x65FC10", "LENGTH": 3, "COUNT": 2, "BYTES": "31C0C3", "WRITTEN": false}}
```

**Errors:** `INVALID_ARGS` (3) with the line and the reason when the text does
not assemble; `OPERATION_FAILED` (12) when the write fails.

**Notes:** New code longer than the instructions it replaces runs into the ones
after them, and shorter code leaves a tail of the old one: compare `LENGTH` with
what [`/decode_insn`](#decode_insn) shows there first and fill up with `nop`.

```sh
curl --get --data-urlencode "text=xor eax, eax; ret" -d "address=0x65FC10" "http://192.168.1.50:2567/assemble"
```

---

## `/debug_dump`

Saves the process as an ELF core file, which gdb, IDA and LLDB open. A running
process is paused while it is written.

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `full` | `bool` | false | Keep all readable memory, not just what a crash needs. |
| `download` | `bool` | false | Send the core file as the answer instead of saving it on the console. |
| `pid`, `exec`, `tid`, `aid` | selector | | Auto-attach only. |

**Behavior:** a small dump has every thread's general and FPU registers, the
top of its stack (64 KB, or 512 KB for the stop thread), the code it is at, and
the memory the stop thread's registers point to. A full one is as large as the
process, several gigabytes for a game, and takes minutes; other target commands
answer `TARGET_BUSY` meanwhile. Breakpoint bytes show as the original code.

Saved dumps go to `/data/NexusFramework/dumps` as
`<title ID>-<UTC time>.core`, next to a `.txt` with the registers, every
thread's call stack (by module and offset) and the loaded modules.

**Response:** (without `download`)

```json
{"RESPONSE": {"PATH": "/data/NexusFramework/dumps/CUSA00001-20260101-120000.core", "REPORT": "/data/NexusFramework/dumps/CUSA00001-20260101-120000.txt", "SIZE": 12582912, "FULL": false, "THREADS": 84, "REGIONS": 171}}
```

**Errors:** `OPERATION_FAILED` (12) when the process cannot be stopped, its
memory map cannot be read, or the disk is too full; attach errors;
`TARGET_BUSY` (7).

```sh
curl -o game.core "http://192.168.1.50:2567/debug_dump?download=1"
```

---

## `/debug_crash_dumps`

Turns saving a small dump on every `EXCEPTION` on or off. It is off when the
payload starts, needs the debugger attached, and saves at most five dumps per
session.

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `on` | `bool` | leave as is | Turn it on or off. |

**Response:** `{"ON": true, "FOLDER": "/data/NexusFramework/dumps"}`. The
`EXCEPTION` event has the file in `DUMP`, or the reason there is none in
`DUMP_ERROR`.

```sh
curl "http://192.168.1.50:2567/debug_crash_dumps?on=1"
```
