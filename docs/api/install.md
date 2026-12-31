# Payloads and packages

Send a payload to the console's own loader, and install packages from a link or
from a file on the console.

Handlers: `source/commands/install.cpp`. Routes: `source/http/router.cpp`.

## Conventions on this page

- Every route accepts `GET` or `POST`. Failures are HTTP 200 with an `ERROR`,
  `MESSAGE` and `DETAIL`; see [Errors](../errors.md).
- **Connect**: a library caller (`X-Nexus-Library` header or `library=1`) must
  have called [`/connect`](connection.md#connect) first. Raw callers are never
  gated.
- None of these routes take the target lock or a process selector.

| Route | Connect | Target lock | Process selector | Platforms |
|---|---|---|---|---|
| [`/send_payload`](#send_payload) | Yes | No | No | PS4, PS5 |
| [`/install_pkg`](#install_pkg) | Yes | No | No | PS4, PS5 |
| [`/install_status`](#install_status) | Yes | No | No | PS4, PS5 |
| [`/install_control`](#install_control) | Yes | No | No | PS4, PS5 |
| [`/uninstall_app`](#uninstall_app) | Yes | No | No | PS4, PS5 |

---

## `/send_payload`

Hands a payload to the loader already listening on the console. Give either a
path on the console, or the payload itself as an `application/octet-stream`
body (64MB at most; other parameters then go in the query string).

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `path` | path | Required without a body | Payload file on the console. |
| `port` | number | Chosen by file type | Loader port to use instead. |

**Loader ports:** ELF and SELF files go to 9021 on either console. Raw `.bin`
payloads go to 9090, and only on the PS4. There is no fallback between them.

**Response:** the port that took it, and the bytes sent.

```json
{"RESPONSE": {"PORT": 9021, "SIZE": 183296}}
```

**Errors:**

| Code | When |
|---|---|
| `INVALID_ARGS` (3) | No path or body, an empty payload, one over 64MB, or a raw payload on the PS5. |
| `NOT_FOUND` (10) | The file cannot be read, or no loader is listening. |
| `OPERATION_FAILED` (12) | The loader hung up part way. |

```sh
curl "http://192.168.1.50:2567/send_payload?path=/data/payloads/example.elf"
curl -H "Content-Type: application/octet-stream" --data-binary @example.elf \
  "http://192.168.1.50:2567/send_payload"
```

---

## Payloads saved in webMAN

webMAN keeps saved payloads in `/data/NexusFramework/payloads`. Files copied
there over FTP show up too. The web server on port 80 offers:

| Path | What it returns |
|---|---|
| `/payloads.json` | The saved payloads: `{"LIST": [{"NAME", "SIZE", "TIME"}]}`. |
| `/payloads/<name>` | One saved payload. |
| `/nexus.elf` | NexusFramework itself, always sent gzip-encoded. |
| `/cache.manifest` | The page's offline list, which names all of the above. |

The console's browser stores everything on the offline list. With NexusFramework
stopped, webMAN still opens from that copy and posts payloads straight to the
loaders: ELF files to 9021, `.bin` files to 9090. **Start Nexus** sends
`nexus.elf` the same way. The ELF loader has to accept HTTP `POST`.

Browsers without this kind of offline copy keep payloads in IndexedDB instead,
which works for as long as the webMAN tab stays open.

A payload cannot read its own file, so the build links NexusFramework twice: once
plain, and once with the plain one packed inside. At start it is written to
`/data/NexusFramework/nexus.elf.gz`, which is where a NexusFramework started from
the plain copy finds it again.

---

## `/install_pkg`

Starts installing a package. The console does it in the background; follow it
with [`/install_status`](#install_status).

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `url` | text | This or `path` | `http://` or `https://` link the console can reach. |
| `path` | path | This or `url` | Package file on the console. |
| `name` | text | The file's name | Name shown while installing. |
| `overwrite` | bool | false | PS4: when the console refuses because the title is already installed, remove that copy first. The PS5 always installs over it. |

**Response:** the install, as in [`/install_status`](#install_status).

**Errors:** `INVALID_ARGS` (3) for a missing or malformed source; `NOT_FOUND`
(10) when `path` does not exist; `OPERATION_FAILED` (12) when the console
refuses to start.

A package file that is cut short is refused before anything starts, and a link
is followed through its redirects so the console gets the final address. On the
PS4, a failed task left in Downloads for the same package is dropped so the
install can be tried again. On the PS5, a request the console refuses is
repeated with the other authority its firmware may expect.

```sh
curl "http://192.168.1.50:2567/install_pkg?path=/data/pkg/example.pkg"
```

---

## `/install_status`

The last 32 installs started since the payload was loaded, oldest first.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `id` | number | All installs | Answer with this install alone. |

**Response:** `{COUNT, LIST}`, or a single entry with `id`.

```json
{"RESPONSE": {"COUNT": 1, "LIST": [{
  "ID": 1, "NAME": "example.pkg", "SOURCE": "/data/pkg/example.pkg",
  "CONTENT_ID": "UP0000-CUSA00001_00-EXAMPLE000000000",
  "STATE": "installing", "DONE": 104857600, "TOTAL": 1073741824
}]}}
```

`STATE` is `installing`, `paused`, `done`, `error`, `cancelled` or `unknown`. `ERROR_TEXT` is only
there when the console gave a reason.

The PS5 can accept an update and then change nothing. When the package is newer
than the installed title, the install is only `done` once the installed version
has really changed; otherwise it ends as `error`. `unknown` means the console
took a reinstall and reports no progress for it; its Downloads list shows it.

**Errors:** `NOT_FOUND` (10) when there is no install with that `id`.

---

## `/install_control`

Pauses, resumes or cancels an install that is still going.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `id` | number | Required | From `/install_pkg` or `/install_status`. |
| `action` | text | Required | `pause`, `resume` or `cancel`. |

**Response:** the install, as in [`/install_status`](#install_status).

**Errors:** `INVALID_ARGS` (3) for an unknown action or an install that is
over; `NOT_FOUND` (10) when there is no install with that `id`;
`OPERATION_FAILED` (12) when the console refuses.

---

## `/uninstall_app`

Uninstalls a title through the console's own installer
(`sceAppInstUtilAppUnInstall`). Saved data is not part of it. This cannot be
undone.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `tid` | text | Required | Title ID, such as `CUSA00001`. |
| `update` | bool | false | Remove only the title's update. |

**Response:**

```json
{"RESPONSE": {"TID": "CUSA00001", "UPDATE_ONLY": false}}
```

**Errors:** `INVALID_ARGS` (3) for something that is not a title ID, a system
title (`NPXS...`) or the running title; `NOT_FOUND` (10) when it is not
installed; `OPERATION_FAILED` (12) with the console's own code when it refuses.

```sh
curl "http://192.168.1.50:2567/uninstall_app?tid=CUSA00001"
```
