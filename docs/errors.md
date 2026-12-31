# Errors

How the NexusFramework payload reports failures, what each error code means, and how
the .NET library surfaces them. All addresses, pids and values below are made-up examples.

## The error envelope

Every API response is `{"RESPONSE": ...}`. An error is:

```json
{
  "RESPONSE": {
    "ERROR": 12,
    "MESSAGE": "The operation failed on the console.",
    "DETAIL": "could not attach to pid 1234: Device busy (errno 16); something else already traces it"
  }
}
```

- `ERROR` - the numeric code (table below). The numbers are part of the wire protocol and
  never change; new codes are only appended.
- `MESSAGE` - a fixed, generic sentence per code.
- `DETAIL` - what actually failed and why: the parameter that was wrong (and the value
  given), the step that failed, and for failed system calls the `strerror` text with the
  errno, e.g. `cannot open /data/example.bin: No such file or directory (errno 2)`. Every
  error the payload sends carries a DETAIL; clients that do not know it can ignore it.

Each connection carries exactly one request and one response; the payload closes the
connection after answering.

## Error codes

| # | Enum (payload) | C# `ApiErrorCode` | MESSAGE | When it occurs | C# exception |
|---|---|---|---|---|---|
| 0 | `UNKNOWN_ERROR` | `Unknown` | Unknown error occurred. Try again later. | An internal payload error: a handler threw an unexpected exception (DETAIL `internal error: ...`), or finished without answering. Not caused by the request. | `NexusApiException` |
| 1 | `NOT_CONNECTED` | `NotConnected` | Not connected to server. Check your network. | A library caller (header `X-Nexus-Library`, or `library=1`) used a command before `/connect`, or the payload restarted / another client called `/disconnect`. | `NexusNotConnectedException` |
| 2 | `INVALID_CMD` | `InvalidCommand` | Command not found. Verify spelling and syntax. | No route with that path, or the HTTP method is not accepted. Usually a library/payload version mismatch. | `NexusInvalidCommandException` |
| 3 | `INVALID_ARGS` | `InvalidArguments` | Invalid parameters. Review and correct input. | A parameter is missing, malformed (`address=0x12zz`), out of range, or names something impossible (pid 0 for a process command). Also: a request body cut short / over 64MB, headers that never ended (HTTP 400), headers over 64KB (HTTP 431), a request that is not HTTP (HTTP 400). Nothing was changed. | `NexusInvalidArgumentsException` |
| 4 | `NO_OPEN_APP` | `NoOpenApp` | No open application. Launch one to proceed. | The command defaults to the running app and none is running (no `pid=`/`exec=`/`tid=`/`aid=` given). | `NexusNoOpenAppException` |
| 5 | `PS4_ONLY` | `PS4Only` | This can only be ran on a PlayStation 4 system. | The command exists only on PS4 (e.g. `/dump_kernel` on a PS5). | `NexusPlatformException` |
| 6 | `PS5_ONLY` | `PS5Only` | This can only be ran on a PlayStation 5 system. | The command exists only on PS5. | `NexusPlatformException` |
| 7 | `TARGET_BUSY` | `TargetBusy` | Another command is using the target. Try again shortly. | A ptrace/target command waited 10 s for another one to finish (DETAIL names the holder), a value scan is already running, or every request worker is busy (HTTP 503). Nothing was done. | `NexusTargetBusyException` |
| 8 | `NOT_ATTACHED` | `NotAttached` | The debugger is not attached to a process. | A debugger command that needs an existing session. | `NexusDebuggerStateException` |
| 9 | `NOT_STOPPED` | `NotStopped` | The process must be stopped for this. Stop it first. | e.g. `/debug_step` while the process runs. | `NexusDebuggerStateException` |
| 10 | `NOT_FOUND` | `NotFound` | Nothing matches the given id or address. | No process for the selector, no such module / symbol / file / breakpoint / hook / scan session; a process that vanished (`ESRCH`); a file that does not exist (`ENOENT`). | `NexusNotFoundException` |
| 11 | `LIMIT_REACHED` | `LimitReached` | A limit was reached. Remove something first. | All breakpoint slots or all four hardware debug registers are in use. | `NexusLimitReachedException` |
| 12 | `OPERATION_FAILED` | `OperationFailed` | The operation failed on the console. | The request was valid but the console failed it: a system call, ptrace attach, remote mmap/munmap/mprotect, kernel copy, file write, SCE call (with its hex result), or the payload ran out of memory (`out of memory: ...`). DETAIL names the step and errno. | `NexusOperationFailedException` |

All C# exception types above derive from `NexusApiException` (properties `Code`,
`Detail`, `Command`, `HttpStatus`, `IsTransient`), so `catch (NexusApiException)` still
catches every payload error. Unknown future codes arrive as `NexusApiException` itself.

### How unexpected exceptions inside the payload are reported

The router contains every exception a command throws, releases the target lock and any
ptrace attach, and answers:

| Exception | Code | DETAIL |
|---|---|---|
| `request_error` (parameter helpers, target lookup) | its own code | its text |
| `std::bad_alloc` | `OPERATION_FAILED` | `out of memory: ... ask for less (a smaller length=, count= or max=)` |
| `std::length_error` | `OPERATION_FAILED` | `out of memory: a buffer would be too large: ...` |
| `std::system_error` / `std::filesystem::filesystem_error` | `OPERATION_FAILED` | `what()` (path and errno text) |
| `std::invalid_argument`, `std::out_of_range` | `INVALID_ARGS` | `a parameter is not a valid number / out of range: ...` |
| any other `std::exception` | `UNKNOWN_ERROR` | `internal error: <what()>` |
| anything else | `UNKNOWN_ERROR` | `internal error: the command threw an unknown exception` |

Downloads (`/download_file`, `/dump_module`, `/dump_kernel?download=1`, memory reads
without `raw=1`) send their status line and `Content-Length` before the data. If they
fail after that, no error can be sent: the connection is closed early, and the client
sees a truncated download (C#: `NexusConnectionException`).

## HTTP status codes

| Status | Body | When |
|---|---|---|
| 200 | the response, or a JSON error | Every command answer, success or error. Check `ERROR`, not the status. |
| 204 | none | CORS preflight (`OPTIONS`). |
| 400 | JSON error, `INVALID_ARGS` | Headers that never ended within 30 s, or not an HTTP request at all. |
| 431 | JSON error, `INVALID_ARGS` | Request headers over 64KB. |
| 503 | JSON error, `TARGET_BUSY` | Every request worker is busy, or no worker thread could be started. Nothing ran. |

Error bodies always have `Content-Type: application/json`; binary responses are
`application/octet-stream` (or `image/png` for icons). A client that asked for bytes must
check the content type: a failure comes back as JSON.

## Transport-level failures

These happen below the API, so there is no envelope:

| Situation | Typical cause | C# |
|---|---|---|
| Connection refused | Payload not running, or wrong port (API is 2567) | `NexusConnectionException`, `SocketError = ConnectionRefused`, `RequestMayHaveRun = false` |
| Host / network unreachable, connect timed out | Wrong IP, console off or in rest mode, network down | `NexusConnectionException`, `RequestMayHaveRun = false` |
| Connection reset / aborted | Payload crashed, was unloaded or restarted mid-request | `NexusConnectionException`, `RequestMayHaveRun = true` |
| Connection closed before the whole reply | A download cut short (see above) | `NexusConnectionException`, `RequestMayHaveRun = true` |
| No reply within the request's time budget | Long operation, or a hung connection | `NexusTimeoutException` (`Command`, `Timeout`) |
| Reply that is not the payload's (non-JSON error status, missing `RESPONSE`, empty body) | Something else on the port, or a proxy | `InvalidResponseException` |
| Reply that is not valid JSON | Same | `InvalidJsonException` |
| Sending a payload to a loader fails | Loader not listening / connection dropped | `NexusConnectionException` (`Command = "send_payload"`) |

`NexusConnectionException` keeps the original exception as `InnerException` and exposes
`Host`, `Port`, `Command` and `SocketError`. Cancelling through your own
`CancellationToken` still throws `OperationCanceledException`.

## Guidance for client authors

- **Read `DETAIL`.** It is the actionable part; `MESSAGE` is generic. Log it with the command.
- **`TARGET_BUSY` / HTTP 503: retry.** Nothing was done. Back off briefly (tens to hundreds
  of ms) and resend. The .NET library already retries 3 times before throwing
  `NexusTargetBusyException`.
- **`NOT_CONNECTED`: reconnect.** Call `/connect` (after checking `/version`) and resend
  once. The C# `Library` does this automatically once per call.
- **`INVALID_ARGS` / `INVALID_CMD`: do not retry.** Fix the request; for `INVALID_CMD`
  check that library and payload versions match.
- **`NOT_FOUND` / `NO_OPEN_APP`:** the target is gone or not there yet (game closed,
  module unloaded). Refresh your process/module list before retrying.
- **`OPERATION_FAILED`:** the console refused the operation. Retrying the same request
  rarely helps unless the DETAIL points at something transient (`Device busy` while
  another tool traces the process, a process that was mid-exit).
- **`UNKNOWN_ERROR`:** a payload bug. Report it with the DETAIL and the payload log.
- **Connection refused / unreachable:** safe to retry, the request never ran. Check that
  the payload is loaded and the IP is right.
- **Reset / closed early / timeout:** the request may have run. Retry only commands that
  change nothing (reads, lists, status); for writes, injections and debugger commands,
  query the state first.
- Most commands are not idempotent even when sent with GET: do not let an HTTP client or
  proxy retry them automatically.
