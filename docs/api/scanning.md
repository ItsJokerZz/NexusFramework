# Scanning

Array-of-bytes scans, cross-reference search and value scans (the "find the
health value" kind: first scan, then narrow it down). Everything runs on the
console, so only results cross the network.

Handlers: `source/commands/scanner.cpp`. Routes: `source/http/router.cpp`.

## Conventions on this page

- Every route accepts `GET` or `POST`; parameters come from the query string,
  a form body or a JSON body. Answers are `{"RESPONSE": <data>}`; errors are
  `{"RESPONSE": {"ERROR": <code>, "MESSAGE": "...", "DETAIL": "..."}}`.
- **Connect**: none of these routes is `OPEN`; a library caller must
  [`/connect`](connection.md#connect) first or gets `NOT_CONNECTED` (1).
- **Target lock**: none of these routes takes it. Memory is read through the
  kernel: the process is never attached or stopped, and other commands keep
  running meanwhile.
- **Process selector**: `pid=`, `exec=`, `tid=` or `aid=`, else the running app
  (which is `SceShellUI` when no game runs); see
  [Process selection](processes.md#process-selection). No match: `NOT_FOUND`
  (10); nothing running at all: `NO_OPEN_APP` (4).
- Breakpoints planted by the [debugger](debugger.md) are invisible to scans:
  their original bytes are read, not `0xCC`.

### Number formats

| Format | Accepts | Malformed value |
|---|---|---|
| `num` | Decimal, or hex with `0x`. A leading zero is still decimal. | `INVALID_ARGS` (3): `<key>= must be a number (decimal, or hex with 0x)`. |
| `hex` | Hex, with or without `0x`. | `INVALID_ARGS` (3): `<key>= must be a hex number (0x1A2B or 1A2B)`. |
| `bool` | `1`, `true`, `yes`, `on` (any case) are true; any other non-empty value is false. | - |

An empty parameter counts as absent.

| Route | Connect | Target lock | Process selector | Platforms |
|---|---|---|---|---|
| [`/aob_scan`](#aob_scan) | Yes | No | Yes | PS4, PS5 |
| [`/find_xrefs`](#find_xrefs) | Yes | No | Yes | PS4, PS5 |
| [`/scan_start`](#scan_start) | Yes | No | Yes | PS4, PS5 |
| [`/scan_next`](#scan_next) | Yes | No | No (the session's process) | PS4, PS5 |
| [`/scan_results`](#scan_results) | Yes | No | No | PS4, PS5 |
| [`/scan_status`](#scan_status) | Yes | No | No | PS4, PS5 |
| [`/scan_clear`](#scan_clear) | Yes | No | No | PS4, PS5 |

There are no PS4/PS5 differences in the scanner itself. Memory the kernel copy
cannot read is skipped and counted in `UNREADABLE`.

## Region selection

`/aob_scan` and `/scan_start` choose the memory they cover the same way:

| Name | Format | Default | Meaning |
|---|---|---|---|
| `start`, `end` | `hex` | whole process | An address range `[start, end)`. Both or neither; `end` must be above `start`. |
| `module` | string | none | One module's memory: name matched exactly (case ignored), else by prefix; `main`, `executable`, `eboot` or `eboot.bin` mean the game's executable (handle 0). Narrows `start`/`end` when both are given. A module's memory runs from its base through the adjacent mappings after it, up to the next module or the first gap. |
| `prot` | `num` | see below | Protection bits: 1 read, 2 write, 4 execute. A mapping matches when it has **all** the given bits. |

- With no range and no module, a mapping is scanned when its protection
  matches: `/aob_scan` by default takes mappings that are readable **or**
  executable (code is often execute-only); `/scan_start` by default takes
  mappings that are readable **and** writable.
- With a range or a module, every mapping inside it is scanned whatever its
  protection, unless `prot=` is given.
- Guard pages (no access at all) are always skipped. Adjacent mappings are
  merged, so a match spanning two of them is still found.
- If the memory map cannot be read, a given range is scanned as is; without one
  the request fails.

Region errors are `INVALID_ARGS` (3): `give both start= and end=`; `end must be
above start`; `no loaded module named like '<module>'`; `the range does not
overlap that module`; `no mapped memory matches`; `could not read the process
memory map`.

## Byte patterns

Used by `/aob_scan` and by `/scan_start` with `type=bytes`.

- Tokens are separated by spaces, commas or tabs: `48 8B 05 ?? ?? ?? ??`.
- A wildcard byte is `?`, `??`, `*` or `**`. Either nibble can be a wildcard on
  its own: `4?`, `?F`.
- A single token longer than two characters is the packed form, read two
  characters at a time: `488B05????????`. It must have an even length (so a
  wildcard byte is `??` there).
- At most 4096 bytes, and at least one byte with both nibbles known.

Errors (`INVALID_ARGS`): `pattern is empty or too long`; `packed pattern needs
an even number of characters`; `bad pattern token '<t>'`; `pattern needs at
least one fully known byte`.

---

## `/aob_scan`

Finds a byte pattern in the target's memory.

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `pattern` (or `sig`) | pattern | required | The bytes to find, see [Byte patterns](#byte-patterns). |
| `max` | `num` | 100 | Most results to return, clamped to 1..100000. |
| `align` | `num` | 1 | Only matches whose address is a multiple of this. |
| `first` | `bool` | false | Stop at the first match (`max=1`). |
| `start`, `end`, `module`, `prot` | | | [Region selection](#region-selection). |
| `pid`, `exec`, `tid`, `aid` | selector | running app | Target process. |

**Response:**

| Key | Type | Meaning |
|---|---|---|
| `COUNT` | integer | Number of results. |
| `RESULTS` | array | Match addresses (hex strings), in address order. |
| `REGIONS` | integer | Memory regions scanned (after merging). |
| `SCANNED` | integer | Bytes read. |
| `UNREADABLE` | integer | Bytes that could not be read (skipped). |
| `TRUNCATED` | bool | `COUNT` reached `max`. Also true when exactly `max` matches exist. |
| `TIME_MS` | integer | Time taken. |

```json
{"RESPONSE": {"COUNT": 2, "RESULTS": ["0x65FC10", "0x7A01C4"], "REGIONS": 14, "SCANNED": 52428800, "UNREADABLE": 0, "TRUNCATED": false, "TIME_MS": 412}}
```

**Errors:** `INVALID_ARGS` (3) for pattern, number and region errors;
selector errors.

```sh
curl "http://192.168.1.50:2567/aob_scan?pid=97&module=main&pattern=48%208B%2005%20%3F%3F%20%3F%3F%20%3F%3F%20%3F%3F"
curl "http://192.168.1.50:2567/aob_scan?pid=97&module=main&pattern=488B05????????&first=1"
```

**Many patterns at once:** a JSON body with `patterns`, an array of 1 to 256
patterns, finds them all in one pass over memory, which is much faster than one
request each. `max` is then the most results per pattern (default 1, at most
1000), and `align` and `first` are not used. `RESULTS` holds one array per
pattern, in order, and `MISSING` counts the patterns that were not found:

```json
{"RESPONSE": {"COUNT": 2, "MISSING": 1, "RESULTS": [["0x65FC10"], []], "REGIONS": 14, "SCANNED": 52428800, "UNREADABLE": 0, "TIME_MS": 431}}
```

```sh
curl -d '{"pid": 97, "module": "main", "patterns": ["48 8B 05 ?? ?? ?? ??", "55 48 89 E5"]}' "http://192.168.1.50:2567/aob_scan"
```

---

## `/find_xrefs`

Finds where an address is used: code that calls or jumps to it, code that
reads, writes or takes its address, immediates equal to it, and 8-byte
pointers to it in data.

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `address` | `hex` | required, non-zero | The address to look for. |
| `size` | `num` | 1 | Widens the target to `[address, address+size)`, so a reference into a structure or an array counts. Clamped to 1..2^30. |
| `max` | `num` | 500 | Most results, clamped to 1..10000. |
| `data` | `bool` | true | Also search data mappings for pointers. |
| `module` | string | `main` | Code to search: a module (as in [Region selection](#region-selection)), or `all` / `*` for every executable mapping. |
| `start`, `end` | `hex` | none | Narrow the search to a range (within the module, if one is given). |
| `pid`, `exec`, `tid`, `aid` | selector | running app | Target process. |

**What is searched:**

- **Code**: every executable mapping in scope, decoded as a linear sweep of
  instructions (an undecodable byte is skipped). Hits:

  | `KIND` | Instruction |
  |---|---|
  | `call` | `call rel32` to the target, or an indirect call through memory at the target (`call [target]`, rip-relative or absolute `disp32`): the target is then the function pointer, not the function. |
  | `jump` | A relative jump, conditional jump, `loop`/`jrcxz` to the target, or an indirect `jmp [target]` as above. |
  | `lea` | `lea` of the target. |
  | `data` | Any other instruction with a `disp32` memory operand at the target (rip-relative, or an absolute/table base). |
  | `imm` | A 64-bit immediate, or a 32-bit immediate zero- or sign-extended, equal to the target. |

- **Data** (`KIND` `pointer`): 8-byte-aligned values in the non-executable
  mappings in scope that point into the target. Searched only when `data` is
  true **and** the scope is one module or an explicit range (with `module=all`
  and no `start`/`end`, the heap would be too much to search).

Code results come first, then pointers.

**Response:**

| Key | Type | Meaning |
|---|---|---|
| `COUNT` | integer | Number of results. |
| `RESULTS` | array | `{ADDRESS, KIND, BYTES}`; `BYTES` (the instruction, hex) is absent for `pointer`. |
| `TRUNCATED` | bool | `max` was reached. |
| `CODE_SCANNED` | integer | Code bytes decoded. |
| `DATA_SCANNED` | integer | Data bytes searched for pointers. |
| `DATA_SEARCHED` | bool | Whether data was searched at all. |
| `UNREADABLE` | integer | Bytes that could not be read. |
| `TIME_MS` | integer | Time taken. |

```json
{"RESPONSE": {"COUNT": 3, "RESULTS": [{"ADDRESS": "0x4A21F0", "KIND": "call", "BYTES": "E81BDA1B00"}, {"ADDRESS": "0x5B0C33", "KIND": "lea", "BYTES": "488D05D6EF0A00"}, {"ADDRESS": "0x1E80A48", "KIND": "pointer"}], "TRUNCATED": false, "CODE_SCANNED": 25165824, "DATA_SCANNED": 8388608, "DATA_SEARCHED": true, "UNREADABLE": 0, "TIME_MS": 930}}
```

**Errors:** `INVALID_ARGS` (3): `address= is required`, number formats, range
and module errors; `OPERATION_FAILED` (12): `could not read the process memory
map`; selector errors.

**Notes:** A linear sweep can decode data inside text as instructions, so
expect the occasional false positive or miss there. Short (`disp8`) operands are
not considered.

```sh
curl "http://192.168.1.50:2567/find_xrefs?pid=97&address=0x65FC10"
```

---

## Value scan session

`/scan_start`, `/scan_next`, `/scan_results`, `/scan_status` and `/scan_clear`
share one scan session for the whole payload (not per client), kept in memory
until it is replaced, cleared, or the payload stops. Only one of these
commands runs at a time: while a pass runs, the others answer `TARGET_BUSY` (7)
with `DETAIL` `a scan is already running` (`/scan_status` answers
`{"ACTIVE": true, "BUSY": true}` instead, and [`/scan_cancel`](#scan_cancel)
stops the pass).

Every answer about the session has these keys:

| Key | Type | Meaning |
|---|---|---|
| `ACTIVE` | bool | A session exists. |
| `PID` | integer | Its process. |
| `TYPE` | string | `u8`, `u16`, `u32`, `u64`, `i8`, `i16`, `i32`, `i64`, `f32`, `f64`, `bytes` or `string`. |
| `SIZE` | integer | Bytes per value (the pattern length for `bytes`/`string`). |
| `PASSES` | integer | Scans done (first scan = 1). |
| `COUNT` | integer | Results; after an unknown-value first scan, the number of candidates. |
| `UNKNOWN` | bool | The session holds a memory snapshot (an unknown-value first scan) rather than a result list. |
| `TRUNCATED` | bool | A pass stopped at `max` results. |
| `CANCELLED` | bool | The last pass was cut short by `/scan_cancel`. |
| `TIME_MS` | integer | Time the request's pass took (0 for queries). |
| `SCANNED` | integer | Bytes the last pass read. |
| `UNREADABLE` | integer | Bytes the last pass could not read. |
| `REGIONS` | integer | Regions the first pass covered. |

### Types and comparisons

| `type=` | Also accepted | Size |
|---|---|---|
| `u8` | `byte` | 1 |
| `u16` | `ushort` | 2 |
| `u32` | `uint` | 4 |
| `u64` | `ulong` | 8 |
| `i8` | `sbyte` | 1 |
| `i16` | `short` | 2 |
| `i32` (default) | `int` | 4 |
| `i64` | `long` | 8 |
| `f32` | `float` | 4 |
| `f64` | `double` | 8 |
| `bytes` | `aob` | pattern length |
| `string` | | text length (doubled with `utf16=1`) |

| `compare=` | Also accepted | Matches when | Needs |
|---|---|---|---|
| `exact` (default) | `eq` | value == `value` | `value` |
| `not` | `ne` | value != `value` | `value` |
| `bigger` | `gt` | value > `value` | `value` |
| `smaller` | `lt` | value < `value` | `value` |
| `between` | | `value` <= value <= `value2` | `value`, `value2` |
| `unknown` | `any` | always (first scan: snapshot) | |
| `increased` | | value > previous | a previous pass |
| `decreased` | | value < previous | a previous pass |
| `changed` | | value != previous | a previous pass |
| `unchanged` | | value == previous | a previous pass |
| `increased_by` | | value == previous + `value` | a previous pass, `value` |
| `decreased_by` | | value == previous - `value` | a previous pass, `value` |

Type and comparison names are case-insensitive.

**Values** are parsed as the scan type:

- Integer types: C `strtoll`/`strtoull` base 0, so decimal, `0x` hex, and a
  leading `0` is **octal**. Unsigned types refuse `-`. The value is then cast to
  the type's width (`value=300` with `u8` becomes 44).
- `f32`/`f64`: C `strtod` (decimal, exponent, hex floats, `inf`, `nan`).
- The whole text must be the number.
- For floats, `exact`, `not`, `increased_by` and `decreased_by` compare within
  `epsilon` (default 0); `bigger`, `smaller` and `between` compare plainly.
  Integer arithmetic for `increased_by`/`decreased_by` wraps at the type's width.

---

## `/scan_start`

Starts a new value scan, replacing the current session.

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `type` | name | `i32` | Value type. |
| `compare` | name | `exact` | `exact`, `not`, `bigger`, `smaller`, `between` or `unknown`. The previous-value comparisons are refused on a first scan. |
| `value` | per type | see table | The operand; for `bytes`, a [byte pattern](#byte-patterns); for `string`, the text (percent-decoding applies, `+` stays `+`). |
| `value2` | per type | | Upper bound for `between`. |
| `epsilon` | decimal | 0 | Float tolerance (its absolute value is used). Must be finite. |
| `simple` | `bool` | false | Floats only: leave out values a game would hardly use (not a number, infinite, or not 0 and outside 0.000001 to 1000000000 in size). |
| `utf16` | `bool` | false | `string` only: look for the text as UTF-16LE (each byte followed by a zero byte; ASCII only). |
| `align` | `num` | type size (1 for `bytes`/`string`) | Only addresses on this alignment. At least 1, at most 262144. |
| `max` | `num` | 1000000 | Most results, clamped to 1..1000000. |
| `start`, `end`, `module`, `prot` | | | [Region selection](#region-selection). Default: readable and writable mappings. |
| `pid`, `exec`, `tid`, `aid` | selector | running app | Target process. |

**Behavior:**

- **Numeric, known value:** every aligned value in the regions is compared;
  matches (address and value) are listed.
- **`bytes` / `string`:** only `exact`. Each match remembers its first 8
  bytes, which later passes compare with `changed`/`unchanged`.
- **`compare=unknown`:** numeric types only. Nothing is listed: the regions
  are copied, and the next `/scan_next` compares against that copy. Up to 256
  MiB is kept in the console's memory; more goes to a temporary file in
  `/data/NexusFramework` (at most 16 GB, and only with 1 GB of free space
  to spare), which is slower and is deleted with the session. `COUNT` is the number of
  aligned candidates; `/scan_results` lists nothing until the next pass.

**Response:** the session keys.

```json
{"RESPONSE": {"ACTIVE": true, "PID": 97, "TYPE": "i32", "SIZE": 4, "PASSES": 1, "COUNT": 1834, "UNKNOWN": false, "TRUNCATED": false, "TIME_MS": 1260, "SCANNED": 402653184, "UNREADABLE": 0, "REGIONS": 311}}
```

**Errors:**

| Code | When / `DETAIL` |
|---|---|
| `TARGET_BUSY` (7) | `a scan is already running`. |
| `INVALID_ARGS` (3) | `unknown type=`; `unknown compare=`; `a first scan has no previous values to compare`; `value= must be a valid <type> number`; `value= and value2= must both be valid <type> numbers`; `epsilon= must be a number`; `bytes and string scans only support exact`; `value= is required` / `value= is too long` (string, 4096 bytes max); pattern errors; `align must be at most 262144`; region and number-format errors. |
| `OPERATION_FAILED` (12) | `not enough memory on the console for the copy; narrow the scan`. |
| `NOT_FOUND` (10), `NO_OPEN_APP` (4) | Selector errors. |

```sh
curl "http://192.168.1.50:2567/scan_start?pid=97&type=i32&value=100"
curl "http://192.168.1.50:2567/scan_start?pid=97&type=f32&compare=unknown&module=main"
curl "http://192.168.1.50:2567/scan_start?pid=97&type=string&value=Player1&utf16=1"
```

---

## `/scan_next`

Narrows the session: re-reads its results and keeps those that match, with
their new values. Always acts on the session's process; selector parameters
are ignored.

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `compare` | name | `exact` | Any comparison. `bytes`/`string` sessions accept only `changed` and `unchanged` (comparing the first 8 bytes). |
| `value`, `value2`, `epsilon`, `simple` | | | As in `/scan_start`, when the comparison needs them. |
| `max` | `num` | 1000000 | Only after an unknown-value first scan: most results the pass may list. |

**Behavior:**

- After an unknown-value first scan, the snapshot is compared with memory now,
  the matches become the result list and the snapshot is freed. `unknown` is
  refused here (`compare the values now: increased, decreased, changed,
  unchanged or a value`).
- Otherwise every result is re-read (a value that can no longer be read is
  dropped). `unknown` keeps every readable result and just refreshes its value.

**Response:** the session keys (`PASSES` incremented).

```json
{"RESPONSE": {"ACTIVE": true, "PID": 97, "TYPE": "i32", "SIZE": 4, "PASSES": 2, "COUNT": 3, "UNKNOWN": false, "TRUNCATED": false, "TIME_MS": 4, "SCANNED": 7336, "UNREADABLE": 0, "REGIONS": 311}}
```

**Errors:** `TARGET_BUSY` (7); `NOT_FOUND` (10) `no scan in progress; start
one`; `INVALID_ARGS` (3): `unknown compare=`, `bytes/string next scans support
changed or unchanged only`, value errors as in `/scan_start`.

```sh
curl "http://192.168.1.50:2567/scan_next?compare=decreased"
curl "http://192.168.1.50:2567/scan_next?compare=exact&value=87"
```

---

## `/scan_results`

A page of the session's results.

**Parameters:**

| Name | Format | Required / default | Meaning |
|---|---|---|---|
| `offset` | `num` | 0 | First result. |
| `count` | `num` | 100 | Results to return, at most 10000. |
| `live` | `bool` | false | Re-read each value now instead of the one from the last pass (numeric types only). A value that cannot be read keeps its last value. |

**Response:** the session keys, plus:

| Key | Type | Meaning |
|---|---|---|
| `OFFSET` | integer | The `offset` used. |
| `RESULTS` | array | `{ADDRESS, VALUE, PREVIOUS}`. `VALUE` is a string: decimal for integer types, `%.9g` for floats. Absent for `bytes`/`string`. `PREVIOUS` is the value the pass before last found, once there is one. |

```json
{"RESPONSE": {"ACTIVE": true, "PID": 97, "TYPE": "i32", "SIZE": 4, "PASSES": 2, "COUNT": 3, "UNKNOWN": false, "TRUNCATED": false, "TIME_MS": 0, "SCANNED": 7336, "UNREADABLE": 0, "REGIONS": 311, "OFFSET": 0, "RESULTS": [{"ADDRESS": "0x2A40C18", "VALUE": "87"}, {"ADDRESS": "0x2A40D20", "VALUE": "87"}, {"ADDRESS": "0x31F7004", "VALUE": "87"}]}}
```

**Errors:** `TARGET_BUSY` (7); `NOT_FOUND` (10) `no scan in progress; start
one`; number formats.

```sh
curl "http://192.168.1.50:2567/scan_results?offset=0&count=50&live=1"
```

---

## `/scan_status`

The session as it stands.

**Parameters:** none.

**Response:** the session keys (`ACTIVE` false and zeroes when there is no
session), or `{"ACTIVE": true, "BUSY": true}` while a pass runs.

```json
{"RESPONSE": {"ACTIVE": true, "BUSY": true}}
```

**Errors:** none from the handler.

```sh
curl "http://192.168.1.50:2567/scan_status"
```

---

## `/scan_cancel`

Stops the pass that is running. The pass ends within a moment and its own
request answers as usual, with `CANCELLED` true and the results found so far.

**Parameters:** none.

**Response:** `{"RESPONSE": {"CANCELLED": true}}`, or `false` when no pass was
running.

**Errors:** none from the handler.

```sh
curl "http://192.168.1.50:2567/scan_cancel"
```

---

## `/scan_clear`

Drops the session and frees its memory (results or snapshot).

**Parameters:** none.

**Response:**

```json
{"RESPONSE": "Action completed successfully."}
```

**Errors:** `TARGET_BUSY` (7) while a pass runs.

```sh
curl "http://192.168.1.50:2567/scan_clear"
```
