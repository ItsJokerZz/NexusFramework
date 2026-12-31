# Connection and session

Session commands: liveness, version, the library connection gate, payload
shutdown and request metrics. All of them are `OPEN` routes: they answer
library callers that have not called `/connect`.

Handlers: `source/commands/connection.cpp`. Routes: `source/http/router.cpp`.

## Conventions on this page

- Every route accepts `GET` or `POST` (`HEAD` is treated as `GET`). Parameters
  come from the query string, a form body or a JSON body.
- Every JSON answer is `{"RESPONSE": <data>}`. Failures are also HTTP 200:
  `{"RESPONSE": {"ERROR": <code>, "MESSAGE": "...", "DETAIL": "..."}}`.
  `DETAIL` is present when the handler gave one.
- **Connect**: whether a library caller (one that sends the `X-Nexus-Library`
  header or `library=1`) must have called `/connect` first. Without it, such a
  caller gets `NOT_CONNECTED` (1). Raw callers (curl, a browser) are never
  gated.
- **Target lock**: the route has the router's `TARGET` flag. It runs only
  while it holds the daemon-wide target lock, the lock every ptrace-driving
  command shares. It waits up to 10 seconds for the lock, then answers
  `TARGET_BUSY` (7).
- **Process selector**: whether the route aims at a process chosen with
  `pid=`, `exec=`, `tid=` or `aid=`. See
  [Process selection](processes.md#process-selection).

| Route | Connect | Target lock | Process selector | Platforms |
|---|---|---|---|---|
| [`/status`](#status) (also `/`) | No | No | No | PS4, PS5 |
| [`/version`](#version) | No | No | No | PS4, PS5 |
| [`/connect`](#connect) | No | No | No | PS4, PS5 |
| [`/disconnect`](#disconnect) | No | Yes | No | PS4, PS5 |
| [`/unload`](#unload) | No | Yes | No | PS4, PS5 |
| [`/metrics`](#metrics) | No | No | No | PS4, PS5 |
| [`/find_consoles`](#find_consoles) | No | No | No | PS4, PS5 |

---

## `/status`

Liveness check: reports how long the payload has been running. A request for
`/` is routed here.

**Parameters:** none.

**Response:** a string. The uptime is the payload's own (since it was loaded),
not the console's (that is [`/get_sys_uptime`](system.md#get_sys_uptime)).

```json
{"RESPONSE": "Server is running. Uptime: 0D 2H 14M 9S"}
```

**Errors:** none from the handler.

```sh
curl "http://192.168.1.50:2567/status"
```

---

## `/version`

The payload's version and build.

**Parameters:** none.

**Response:**

| Key | Type | Meaning |
|---|---|---|
| `DATE` | string | Compile date of the payload, C `__DATE__` format (`"Mmm dd yyyy"`, day space-padded). |
| `VERSION` | string | Version string set at build time (`VERSION` in the Makefile). |
| `NUMBER` | integer | Build number set at build time. |

```json
{"RESPONSE": {"DATE": "Dec 19 2026", "VERSION": "1.00", "NUMBER": 42}}
```

**Errors:** none from the handler.

```sh
curl "http://192.168.1.50:2567/version"
```

---

## `/connect`

Opens the gate for library callers: after this, routes that are not `OPEN`
answer callers that identify as the library.

**Parameters:** none.

**Response:**

```json
{"RESPONSE": "Action completed successfully."}
```

**Notes:**

- The connected state is one flag for the whole daemon, not per client. One
  library client's `/connect` opens the gate for every library client, and one
  client's `/disconnect` closes it for all of them.
- There is no authentication. Raw callers do not need `/connect` at all.

```sh
curl -H "X-Nexus-Library: 1" "http://192.168.1.50:2567/connect"
```

---

## `/disconnect`

Ends the library session and releases anything this payload holds on a
process, so a client that goes away does not leave the game stopped.

**Parameters:** none.

**Behavior, in order:**

1. Answers success (before doing the work).
2. Shuts the debugger down: restores every patched breakpoint byte and
   detaches (a no-op when the debugger is not attached).
3. Releases the trace held by [`/suspend_process`](processes.md#suspend_process),
   which lets that process run again.
4. Clears the connected flag (for every library client, see `/connect`).

**Response:**

```json
{"RESPONSE": "Action completed successfully."}
```

**Errors:** `TARGET_BUSY` (7) when another target command holds the lock for
more than 10 seconds (in that case nothing is released).

**Notes:** It releases only the debugger and the suspend trace. Loaded ELFs,
modules, hooks, detours and allocations made in a process stay where they are.

```sh
curl -H "X-Nexus-Library: 1" "http://192.168.1.50:2567/disconnect"
```

---

## `/unload`

Stops the payload. Does everything `/disconnect` does, then stops the
listeners so the process ends.

**Parameters:** none.

**Response:** answered first, before the shutdown starts:

```json
{"RESPONSE": "Action completed successfully."}
```

**Errors:** `TARGET_BUSY` (7) when another target command holds the lock for
more than 10 seconds.

**Notes:**

- After this the API (port 2567), the web UI and the log streams stop
  answering. The payload has to be sent again to come back.
- The debugger is shut down and the suspend trace released first. When a
  tracer exits, the kernel kills the process it was tracing, so this order
  matters.
- Injected code, hooks and allocations are not undone.

```sh
curl "http://192.168.1.50:2567/unload"
```

---

## `/metrics`

Request counters for the API since the payload started.

**Parameters:** none.

**Response:**

| Key | Type | Meaning |
|---|---|---|
| `REQUESTS` | integer | Requests that reached a handler. Not counted: unknown routes, wrong method, `NOT_CONNECTED`, incomplete bodies, `TARGET_BUSY` from the router, and this request itself. |
| `RPS` | number | `REQUESTS` divided by `UPTIME`: the average rate over the whole uptime, not a current rate. |
| `LATENCY` | number | Mean handler time per request, in microseconds. Includes time spent waiting for the target lock. |
| `UPTIME` | number | Seconds since the metrics started (payload start). |
| `CONNECTED` | bool | The library connected flag (see `/connect`). |

```json
{"RESPONSE": {"REQUESTS": 1532, "RPS": 0.18, "LATENCY": 2417.6, "UPTIME": 8504.2, "CONNECTED": true}}
```

**Errors:** none from the handler.

```sh
curl "http://192.168.1.50:2567/metrics"
```

---

## `/find_consoles`

Finds the PS4s and PS5s on the console's network with the discovery broadcast
Remote Play uses (UDP 987 for the PS4, 9302 for the PS5), and checks each one
that is on for a running NexusFramework.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `wait` | number (ms) | 1500, at most 10000 | How long to collect replies. |

**Response:**

```json
{"RESPONSE": {"COUNT": 1, "LIST": [{
  "TYPE": "PS5", "ID": "001122334455", "NAME": "Living room",
  "IP": "192.168.1.50", "SYSTEM_VERSION": "04030000",
  "STANDBY": false, "SELF": false, "NEXUS": true
}]}}
```

`STANDBY` is rest mode, `SELF` the console that answered this request. Ask a
console with `NEXUS` true for `/version` and `/get_sys_info` for the rest.

```sh
curl "http://192.168.1.50:2567/find_consoles?wait=3000"
```

---

## `/ps4debug_server`

The server for [ps4debug, ps5debug and Frame4 tools](../ps4debug.md): its state,
and its switch.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `enabled` | bool | Optional | Turns the server on or off. Without it, only the state is answered. |
| `remember` | bool | Optional, default `true` | Keep the choice for the next start. |

**Response:**

| Key | Type | Meaning |
|---|---|---|
| `ENABLED` | bool | The server is switched on. |
| `PORT`, `LISTENING` | integer, bool | The ps4debug and ps5debug port, and whether it is open. Switched on but not listening means another payload holds the port. |
| `FRAME4_PORT`, `FRAME4_LISTENING` | integer, bool | The same for Frame4. |
| `CLIENTS` | integer | Tools connected now. |

```json
{"RESPONSE": {"ENABLED": true, "PORT": 744, "LISTENING": true, "FRAME4_PORT": 2811, "FRAME4_LISTENING": true, "CLIENTS": 0}}
```

Turning it off closes the connected tools and frees the ports, for example to
load the real ps4debug.

```sh
curl "http://192.168.1.50:2567/ps4debug_server"
curl "http://192.168.1.50:2567/ps4debug_server?enabled=0"
```

---

## `/access_list`

Which devices may use NexusFramework: the HTTP API, webMAN, the kernel log and
the ps4debug ports. An empty list, the default, allows everyone.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `addresses` | JSON list, in a `POST` body | | Up to 64 IPv4 addresses. An empty list allows everyone again. Without it the list is only read. |

The device that sends a list is always added to it, so it cannot lock itself
out, and the console itself is always allowed. The list is kept in
`/data/NexusFramework/access.json`; deleting that file and restarting
NexusFramework allows everyone again.

**Response:** `RESTRICTED`, `ADDRESSES`, and `YOU`, the address the request came
from.

```sh
curl -d '{"addresses": ["192.168.1.10"]}' -H 'Content-Type: application/json' "http://192.168.1.50:2567/access_list"
```

---

## `/startup_commands`

Commands NexusFramework runs by itself, when it starts or when a game starts.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `commands` | JSON list, in a `POST` body | | Replaces the list, up to 64 commands. Without it the list is only read. |

Each command:

| Key | Type | Meaning |
|---|---|---|
| `path` | string | The route, such as `/fan_threshold`. |
| `params` | object | Its parameters. |
| `title` | string | When to run: a title ID for when that game starts, `*` for any game, left out for when NexusFramework starts. |
| `wait` | integer | Seconds to wait first, up to 600. |

They run one after another, in order. A command for a game gets that game's
`pid` unless it names one, and is dropped when the game closes first.
`/unload`, `/system_state` and `/startup_commands` are refused.

**Response:** `COUNT` and `COMMANDS`.

```sh
curl -H 'Content-Type: application/json' "http://192.168.1.50:2567/startup_commands" -d '{"commands": [
  {"path": "/fan_threshold", "params": {"limit": 70}},
  {"path": "/load_module", "params": {"path": "/data/plugins/x.sprx"}, "title": "CUSA00001", "wait": 5}]}'
```
