# Kernel memory

The kernel's base and layout, its memory map, kernel and physical memory reads
and writes, and (PS4) a dump of the kernel image.

Handlers: `source/commands/kernel.cpp`; the PS5 safety checks are in
`source/utils/kernel_memory.cpp`. Routes: `source/http/router.cpp`.

## Conventions on this page

- Every route accepts `GET` or `POST` (`HEAD` is treated as `GET`). Parameters
  come from the query string, a form body or a JSON body.
- Every JSON answer is `{"RESPONSE": <data>}`. Failures are also HTTP 200:
  `{"RESPONSE": {"ERROR": <code>, "MESSAGE": "...", "DETAIL": "..."}}`.
- **Connect**: a library caller (`X-Nexus-Library` header or `library=1`) must
  have called [`/connect`](connection.md#connect) first, else `NOT_CONNECTED`
  (1). Raw callers are never gated.
- **Target lock**: the route has the router's `TARGET` flag and waits up to 10
  seconds for the daemon-wide target lock, then answers `TARGET_BUSY` (7).
- Parameter formats:
  - **hex**: base 16, `0x` optional (`0xFFFFFFFF82200000` or
    `FFFFFFFF82200000`).
  - **number**: decimal, or hex with `0x` (`4096` or `0x1000`; a leading zero
    is still decimal).
  - **hex bytes**: pairs of hex digits, spaces allowed between them, one
    optional leading `0x` (`9090`, `90 90`, `0x9090`). An odd number of digits
    or no bytes at all is refused. In a query string a space must be sent as
    `%20` (`+` is not read as a space here).
  - **bool**: `1`, `true`, `yes` or `on` (any case) is true, any other
    non-empty value is false, absent means the default.
  - A malformed or missing required **hex** / **number** answers
    `INVALID_ARGS` (3) with `DETAIL` naming the key (`"address= is required"`,
    `"address= must be a hex number (0x1A2B or 1A2B), got \"zz\""`).
  - Out of memory on the console (a very large `length`) answers
    `OPERATION_FAILED` (12) with a `DETAIL` that says so.
- Addresses in responses are `0x` followed by uppercase hex.

## PS5 safety checks

On the PS5 the kernel's code is normally execute-only under the hypervisor, and a
kernel read of an address with nothing behind it faults in kernel mode. Both
panic the console. Every PS5 read and write is therefore checked first, and
only these ranges are let through:

- kernel data: from the data base to the end of its mapping (`DATA` to
  `DATA_END` in [`/get_kern_layout`](#get_kern_layout));
- other kernel mappings (heap and the like) whose every page is backed by
  RAM and is not the kernel's code;
- the direct map (from `DMAP`), where the physical address is RAM and not the
  kernel's code.

"RAM" comes from the kernel's own physical memory list, which is found once
by scanning kernel data the first time a range outside kernel data is
checked. That first check can take noticeably longer. If the list is not
found, only kernel data can be read or written.

A refused range answers `INVALID_ARGS` (3) with `DETAIL` `"not read: <reason>"`
or `"not written: <reason>"`, for example `"... touches the kernel's code,
which is execute-only"`, `"0x... is not mapped"` or `"0x... is not RAM
(physical 0x...)"`.

**With a hypervisor exploit** the code can be read like the rest, and the limit
on it is dropped by itself. NexusFramework decides that from two things: the
kernel lets a process map memory writable and executable at once, and every page
of the kernel's code is readable in its page tables. Both show in
[`/get_kern_layout`](#get_kern_layout); the first alone also holds under kstuff
and is not enough.

**On the PS4 nothing is checked.** Any address is passed to the kernel copy
as given.

| Route | Connect | Target lock | Process selector | Platforms |
|---|---|---|---|---|
| [`/get_kern_base`](#get_kern_base) | Yes | No | No | PS4, PS5 |
| [`/get_kern_layout`](#get_kern_layout) | Yes | No | No | PS4, PS5 (PS4 reports the base only) |
| [`/read_kern_memory`](#read_kern_memory) | Yes | No | No | PS4, PS5 (PS5 checked) |
| [`/write_kern_memory`](#write_kern_memory) | Yes | No | No | PS4, PS5 (PS5 checked) |
| [`/get_kern_maps`](#get_kern_maps) | Yes | No | No | PS4, PS5 |
| [`/read_phys_memory`](#read_phys_memory) | Yes | No | No | PS4, PS5 (both checked) |
| [`/write_phys_memory`](#write_phys_memory) | Yes | No | No | PS4, PS5 (both checked) |
| [`/find_kern_memory`](#find_kern_memory) | Yes | No | No | PS4, PS5 (PS5 checked) |
| [`/read_msr`](#read_msr) | Yes | No | No | PS4, PS5 (with kstuff) |
| [`/dump_kernel`](#dump_kernel) | Yes | Yes | No | PS4, PS5 with a hypervisor exploit |

---

## `/get_kern_base`

The kernel's base address.

**Parameters:** none.

**PS4 / PS5:** PS4 answers the kernel image base. PS5 answers the kernel text
(code) base, which on the PS5 cannot be read (see above).

**Response:** a string (example values; the base differs per console and
firmware).

```json
{"RESPONSE": "0xFFFFFFFF82200000"}
```

**Errors:** none from the handler.

```sh
curl "http://192.168.1.50:2567/get_kern_base"
```

---

## `/get_kern_layout`

Where the kernel's code, data and direct map are.

**Parameters:** none.

**Response:**

| Key | Type | Meaning |
|---|---|---|
| `TEXT` | string | Kernel code base (PS4: the image base). |
| `DATA` | string | Kernel data base. PS4: `"0x0"`. |
| `DATA_END` | string | Where the data mapping ends (found by walking the page tables). PS4: `"0x0"`. |
| `DMAP` | string | Direct map base: physical address 0 is readable here. |
| `KERNEL_PATCHES` | bool | The kernel allows memory that is writable and executable at once. |
| `CODE_PAGES_OPEN` | bool | Every page of the kernel's code can be read. |
| `CODE_OPEN` | bool | Both: kernel code can be read, written and dumped. Always true on the PS4. |

PS5 example (values are illustrative):

```json
{"RESPONSE": {"TEXT": "0xFFFFFFFF80000000", "DATA": "0xFFFFFFFF80C00000",
  "DATA_END": "0xFFFFFFFF83400000", "DMAP": "0xFFFF800000000000",
  "KERNEL_PATCHES": true, "CODE_PAGES_OPEN": false, "CODE_OPEN": false}}
```

**Errors:** none from the handler.

```sh
curl "http://192.168.1.50:2567/get_kern_layout"
```

---

## `/read_kern_memory`

Reads kernel memory.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `address` | hex | Required | Kernel virtual address. |
| `length` | number | Required | Bytes to read, 1 to 64 MB (67108864). |
| `raw` | bool | Optional, default `false` | Answer with a JSON text listing instead of the bytes. |

**Response:**

- Default: the bytes, as a download.

  | Header | Value |
  |---|---|
  | `Content-Type` | `application/octet-stream` |
  | `Content-Disposition` | `attachment; filename="memory.bin"` |
  | `Content-Length` | `length` |

- `raw=1`: a JSON string, each byte as `0x` and two uppercase hex digits
  followed by a space (including after the last byte):

  ```json
  {"RESPONSE": "0x7F 0x45 0x4C 0x46 "}
  ```

**Errors:**

| Code | When |
|---|---|
| `INVALID_ARGS` (3) | `address` / `length` missing or malformed; `length` 0 or over 64 MB; PS5: the range was refused (see [PS5 safety checks](#ps5-safety-checks)). |
| `OPERATION_FAILED` (12) | The kernel copy failed (`DETAIL`: `"kernel_copyout of <n> bytes at 0x... failed"`, with the errno text when there is one), or the console could not allocate the buffer. |

**Dangers:** On the PS4 a read of an unmapped kernel address is not checked
and can crash the console.

```sh
curl -o kdata.bin "http://192.168.1.50:2567/read_kern_memory?address=FFFFFFFF80C00000&length=0x1000"
```

---

## `/write_kern_memory`

Writes bytes into kernel memory.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `address` | hex | Required | Kernel virtual address. |
| `data` | hex bytes | Required | Bytes to write. No size limit of its own; bounded by the request size. |

**Response:** `"Action completed successfully."`

**Errors:**

| Code | When |
|---|---|
| `INVALID_ARGS` (3) | `address` missing or malformed; `data` missing or not hex bytes (`"data= must be hex bytes"`); PS5: the range was refused. |
| `OPERATION_FAILED` (12) | The kernel copy failed (`DETAIL`: `"kernel_copyin of <n> bytes at 0x... failed"`, with the errno text when there is one). |

**Dangers:** This changes the running kernel. A wrong address or value can
corrupt kernel state, panic the console, or cause damage that only shows up
later. On the PS4 there is no check of the address at all. On the PS5 the
check only keeps the write off code and unbacked memory; it cannot tell
whether the data is safe to change. The route does not take the target lock.

```sh
curl "http://192.168.1.50:2567/write_kern_memory?address=FFFFFFFF80C01234&data=01000000"
```

---

## `/get_kern_maps`

Every range the kernel has mapped, found by walking its page tables.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `max` | number | Optional, default 20000, at most 200000 | Most ranges to find. |
| `dmap` | bool | Optional, default `false` | List the direct map too. |

**Response:** `COUNT`, `TRUNCATED` (the walk stopped at `max`) and `LIST`:

| Key | Type | Meaning |
|---|---|---|
| `NAME` | string | What the range is, as far as the [layout](#get_kern_layout) tells. |
| `START`, `END` | string | The range. Neighbouring pages with the same protection and following physical addresses are one entry. |
| `PHYSICAL` | string | Physical address of the first page. |
| `PROT` | integer | 1 read, 2 write, 4 execute. |

**Errors:** `OPERATION_FAILED` (12) when the page tables cannot be found or read.

```sh
curl "http://192.168.1.50:2567/get_kern_maps"
```

---

## `/read_phys_memory`

Reads physical memory through the kernel's direct map.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `address` | hex | Required | Physical address. |
| `length` | number | Required | 1 byte to 64 MB. |
| `raw` | bool | Optional, default `false` | Answer with the bytes themselves instead of hex. |

**Behavior:** the range must lie wholly inside the RAM the kernel lists. An
address with no RAM behind it (device registers and the like) can panic the
console, so it is refused, and everything is refused when that list cannot be
found. On the PS5 the kernel's own code is refused as well.

**Response:** as [`/read_kern_memory`](#read_kern_memory).

**Errors:** `INVALID_ARGS` (3) `not read: <reason>`; `OPERATION_FAILED` (12).

```sh
curl "http://192.168.1.50:2567/read_phys_memory?address=0x4000000&length=256"
```

---

## `/write_phys_memory`

Writes physical memory, with the same checks. `address` as above, `data` as in
[`/write_kern_memory`](#write_kern_memory), and the same dangers: the RAM can
belong to the kernel or to any process.

**Response:** `"Action completed successfully."`

**Errors:** `INVALID_ARGS` (3) `not written: <reason>`; `OPERATION_FAILED` (12).

```sh
curl "http://192.168.1.50:2567/write_phys_memory?address=0x4000000&data=00000000"
```

---

## `/find_kern_memory`

Looks for bytes in kernel memory.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `pattern` | text | Required | Hex bytes, `??` for any byte (`48 8B ?? 05`). |
| `address` | hex | Kernel data | Where to start. |
| `length` | number | To the end of kernel data | How far to look, up to 1 GB. Required for an address outside kernel data. |
| `max` | number | 100 | Most results. |

**Response:** `COUNT`, `RESULTS` (addresses), `SCANNED` and `SKIPPED` (bytes read,
and bytes left out because they are not safe to read), `TRUNCATED` (stopped at
`max`) and `TIME_MS`.

**Errors:** `INVALID_ARGS` (3) for a bad pattern or range; `OPERATION_FAILED` (12)
when none of the range can be read safely.

```sh
curl "http://192.168.1.50:2567/find_kern_memory?pattern=48656C6C6F&max=10"
```

---

## `/read_msr`

Reads one of the processor's model-specific registers.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `register` | hex | Required | The register's number, such as `0xC0000082`. |

**Response:** `{"RESPONSE": {"REGISTER": "0xC0000082", "VALUE": "0xFFFFFFFF82200000"}}`

On the PS4 the kernel's own reader does the work. On the PS5 kstuff does, so it
has to be running.

**Errors:** `OPERATION_FAILED` (12) when the processor has no such register, or
nothing on this console can read it.

```sh
curl "http://192.168.1.50:2567/read_msr?register=0xC0000082"
```

---

## `/dump_kernel`

On the PS4, and on a PS5 whose kernel code is open (`CODE_OPEN` in
[`/get_kern_layout`](#get_kern_layout)). Dumps the kernel image, from its base for the image size, either
to a file on the console or as a download.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `download` | bool | Optional, default `false` | Stream the image back instead of writing it on the console. |

**Response:**

- Default: written to `/data/NexusFramework/kernel.elf`, on the PS5 `/data/NexusFramework/kernel.bin` (replacing any existing file); a
  console notification says so, and the answer is
  `"Action completed successfully."`. If any part cannot be read or written,
  the partial file is deleted and the answer is `OPERATION_FAILED` (12).
- `download=1`: binary.

  | Header | Value |
  |---|---|
  | `Content-Type` | `application/octet-stream` |
  | `Content-Disposition` | `attachment; filename="ps4-<firmware>-kernel.elf"` (e.g. `ps4-11.00-kernel.elf`) |
  | `Content-Length` | The kernel image size |

  A 16 KB chunk that cannot be read is sent as zeros, so the length promised
  in the headers is kept. The download can therefore contain zero-filled
  holes without any error.

**Errors:**

| Code | When |
|---|---|
| `OPERATION_FAILED` (12) | On a PS5 whose hypervisor keeps the kernel's code execute-only; nothing is read. |
| `OPERATION_FAILED` (12) | File mode: `/data/NexusFramework/kernel.elf` cannot be created, or a chunk failed to read or write, or closing it failed. `DETAIL` names the step and offset (`"kernel_copyout failed at offset 0x...; the partial dump was removed"`). |
| `TARGET_BUSY` (7) | Another target command held the lock for 10 seconds. |

```sh
curl -o kernel.elf "http://192.168.1.50:2567/dump_kernel?download=1"
```
