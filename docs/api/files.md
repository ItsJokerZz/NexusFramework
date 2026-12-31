# Files

The console's file system: list folders, download, upload, delete, rename,
copy, search, measure, change permissions and make folders. This is how plugins, payloads and dumps get on and off the
console.

Handlers: `source/commands/files.cpp`. Routes: `source/http/router.cpp`.

## Conventions on this page

- Every route accepts `GET` or `POST` (`HEAD` is treated as `GET`). Parameters
  come from the query string, a form body or a JSON body. For
  [`/upload_file`](#upload_file) the body is the file, so its parameters go in
  the query string.
- Every JSON answer is `{"RESPONSE": <data>}`. Failures are also HTTP 200:
  `{"RESPONSE": {"ERROR": <code>, "MESSAGE": "...", "DETAIL": "..."}}`.
- **Connect**: a library caller (`X-Nexus-Library` header or `library=1`) must
  have called [`/connect`](connection.md#connect) first, else `NOT_CONNECTED`
  (1). Raw callers are never gated.
- None of these routes take the target lock or a process selector.
- **number**: decimal, or hex with `0x` (`4096` or `0x1000`; a leading zero is
  still decimal). A malformed one answers `INVALID_ARGS` (3) naming the key.

### Paths

Every path parameter is read as text and must be **absolute and canonical**:

- It starts with `/`.
- No empty, `.` or `..` parts (`//user`, `/user/./x` and `/user/../x` are
  refused).
- Trailing slashes are removed first (`/user/data/` is `/user/data`).
- A `+` in the query string or a form body is read as a space. URL-encode
  paths, and send a literal `+` as `%2B`. Paths in a JSON body are taken as
  is.

A path that breaks these rules answers `INVALID_ARGS` (3).

### Protected paths

[`/delete_path`](#delete_path), [`/set_mode`](#set_mode) and the source of
[`/rename_path`](#rename_path) refuse, with `INVALID_ARGS` (3):

- anything at the top level (`/user`, `/data`, `/system`, `/mnt`, ...), and
- exactly these folders: `/user/data`, `/user/app`, `/user/home`,
  `/user/system`, `/user/appmeta`, `/user/license`, `/user/patch`,
  `/system_data/priv`, `/system_data/settings`.

The list protects those folders themselves, not what is inside them:
`/user/app/CUSA00001` can be deleted. [`/upload_file`](#upload_file) and
[`/make_dir`](#make_dir) have no protected list.

### Errors from the file system

Unless a route says otherwise, a failed system call answers `NOT_FOUND` (10)
when the path does not exist (`ENOENT`) and `OPERATION_FAILED` (12)
otherwise. `DETAIL` is `"<what>: <strerror text>"`.

| Route | Connect | Target lock | Process selector | Platforms |
|---|---|---|---|---|
| [`/list_dir`](#list_dir) | Yes | No | No | PS4, PS5 |
| [`/download_file`](#download_file) | Yes | No | No | PS4, PS5 |
| [`/upload_file`](#upload_file) | Yes | No | No | PS4, PS5 |
| [`/delete_path`](#delete_path) | Yes | No | No | PS4, PS5 |
| [`/rename_path`](#rename_path) | Yes | No | No | PS4, PS5 |
| [`/make_dir`](#make_dir) | Yes | No | No | PS4, PS5 |
| [`/copy_path`](#copy_path) | Yes | No | No | PS4, PS5 |
| [`/hash_file`](#hash_file) | Yes | No | No | PS4, PS5 |
| [`/extract_zip`](#extract_zip) | Yes | No | No | PS4, PS5 |
| [`/fetch_url`](#fetch_url) | Yes | No | No | PS4, PS5 |
| [`/copy_status`](#copy_status) | Yes | No | No | PS4, PS5 |
| [`/copy_cancel`](#copy_cancel) | Yes | No | No | PS4, PS5 |
| [`/find_files`](#find_files) | Yes | No | No | PS4, PS5 |
| [`/path_size`](#path_size) | Yes | No | No | PS4, PS5 |
| [`/set_mode`](#set_mode) | Yes | No | No | PS4, PS5 |

---

## `/list_dir`

Lists a folder. Folders come first, then files, each group sorted by name
(case ignored). `.` and `..` are left out.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `path` | path | Optional, default `/` | Folder to list. |

**Response:**

| Key | Type | Meaning |
|---|---|---|
| `PATH` | string | The folder, as normalized. |
| `COUNT` | integer | Number of entries. |
| `ENTRIES[].NAME` | string | Entry name. Bytes that are not printable ASCII or valid UTF-8 come back as `?`. |
| `ENTRIES[].TYPE` | string | `dir`, `file`, `link` or `other`. A symlink that points at a folder reports `dir`, so it can be browsed. |
| `ENTRIES[].SIZE` | integer | Size in bytes (of the link itself for a symlink). |
| `ENTRIES[].MTIME` | integer | Modification time, Unix seconds. |
| `ENTRIES[].MODE` | integer | Permission bits (`st_mode & 07777`) as a decimal number (`511` is `0777`). |
| `ENTRIES[].LINK` | bool | Present (and `true`) only for symlinks. |

When an entry cannot be `lstat`ed, it has only `NAME` and `TYPE` (`dir` or
`file`, from the directory entry).

```json
{"RESPONSE": {"PATH": "/data", "COUNT": 3, "ENTRIES": [
  {"NAME": "GoldHEN", "TYPE": "dir", "SIZE": 512, "MTIME": 1766152800, "MODE": 511},
  {"NAME": "NexusFramework", "TYPE": "dir", "SIZE": 512, "MTIME": 1766156400, "MODE": 511},
  {"NAME": "payload.bin", "TYPE": "file", "SIZE": 102400, "MTIME": 1766150000, "MODE": 511}
]}}
```

**Errors:** `INVALID_ARGS` (3) for a bad path; `NOT_FOUND` (10) /
`OPERATION_FAILED` (12) when the folder cannot be opened (not a folder,
permission).

```sh
curl "http://192.168.1.50:2567/list_dir?path=/data"
```

---

## `/download_file`

Streams a file back as a download, whatever its size. Can send a byte range
or the end of the file (the web UI's log viewer follows logs this way).

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `path` | path | Required | File to send. |
| `offset` | number | Optional, default `0` | First byte to send. Past the end means an empty body. |
| `length` | number | Optional, default to the end | Most bytes to send from `offset`. |
| `tail` | number | Optional | Send only the last `tail` bytes. When `tail` is smaller than the file, it replaces `offset` and `length`. When it is at least the file size, it is ignored and `offset` / `length` apply. |

**Response:** binary, not JSON.

| Header | Value |
|---|---|
| `Content-Type` | `application/octet-stream` |
| `Content-Disposition` | `attachment; filename="<file name>"` (quotes, backslashes and control characters become `_`) |
| `Content-Length` | Bytes in the range |
| `Access-Control-Expose-Headers` | `Content-Disposition, Content-Length` |

**Errors** (only before the headers are sent):

| Code | When |
|---|---|
| `INVALID_ARGS` (3) | Bad path, malformed `offset` / `length` / `tail`, or the path is a folder. |
| `NOT_FOUND` (10) | The file does not exist. |
| `OPERATION_FAILED` (12) | Cannot open (other than missing), stat or seek it. |

**Notes:** Once the headers are out, an error cannot be reported. A read
failure, or a file that shrinks while being sent, closes the connection with
fewer bytes than `Content-Length`; clients see a truncated download. The
shortfall is written to the payload log.

```sh
curl -o log.txt "http://192.168.1.50:2567/download_file?path=/data/NexusFramework/log.txt&tail=65536"
```

---

## `/upload_file`

Saves the request body as a file on the console.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `path` | path, in the query string | Required | Destination file. Not `/`. |
| *(body)* | bytes | Required | The file. Send with `Content-Type: application/octet-stream` and a `Content-Length` header. At most 64 MB. |

**Behavior:**

- Missing parent folders are created.
- The data is written to `<path>.part`, then renamed over `<path>`, so a
  failed write never leaves half a file under the real name. An existing file
  is replaced.
- The file is made `0777`.
- Only a body that arrived whole is saved. The server stops reading at 64 MB,
  on a 30-second stall, or when the client goes away.

**Response:**

```json
{"RESPONSE": {"PATH": "/data/payloads/example.elf", "SIZE": 204800}}
```

**Errors:**

| Code | When |
|---|---|
| `INVALID_ARGS` (3) | Bad path or `/`; no `Content-Length`; more than 64 MB declared. |
| `OPERATION_FAILED` (12) | The body arrived short (`"upload incomplete: got N of M bytes"`); the `.part` file cannot be created; the write, close or rename failed (`DETAIL`: `"writing <path> failed after <done> of <total> bytes: <errno text>"`; a disk that takes no more bytes reports `ENOSPC`). |

**Dangers:** There is no protected list and no check of what is replaced. An
upload can overwrite any file the payload can write, including system and
settings files. The temporary `<path>.part` also replaces any file already
named that way.

**Notes:**

- Use `POST`. `curl -T` sends `PUT`, which the router refuses.
- Without `Content-Type: application/octet-stream`, the body is also parsed as
  form or JSON parameters. The file is still saved from the raw body, but a
  `path=` inside the body could then be picked up; keep `path` in the query
  string.

```sh
curl -X POST "http://192.168.1.50:2567/upload_file?path=/data/payloads/example.elf" \
  -H "Content-Type: application/octet-stream" \
  --data-binary @example.elf
```

---

## `/delete_path`

Deletes a file, or a folder with everything in it. Symlinks are removed, not
followed.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `path` | path | Required | What to delete. Not a [protected path](#protected-paths). |

**Response:**

| Key | Type | Meaning |
|---|---|---|
| `PATH` | string | What was deleted. |
| `FILES` | integer | Number of files removed. |

```json
{"RESPONSE": {"PATH": "/data/old_dumps", "FILES": 14}}
```

**Errors:**

| Code | When |
|---|---|
| `INVALID_ARGS` (3) | Bad path, or a protected path (`"<path> is protected"`). |
| `NOT_FOUND` (10) | The path does not exist. (Another `lstat` failure, such as a permission error, answers `OPERATION_FAILED`.) |
| `OPERATION_FAILED` (12) | Some entries could not be removed. `DETAIL` gives the count and the first failure. What could be removed is already gone. |

**Dangers:** Recursive and permanent. There is no trash and no confirmation.
The protected list covers only the folders named above, so for example
`/user/app/<title id>` or `/system_data/priv/<anything>` can be deleted.

```sh
curl "http://192.168.1.50:2567/delete_path?path=/data/old_dumps"
```

---

## `/rename_path`

Renames or moves a file or folder on the same file system. Never replaces
what is already at the destination.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `from` | path | Required | Existing file or folder. Not a [protected path](#protected-paths). |
| `to` | path | Required | New path. Must not exist. |

**Behavior:** A regular file is moved with `link()` then `unlink()`, which
refuses an existing `to` atomically. Folders, symlinks, and file systems
without hard links (exFAT USB drives) fall back to checking that `to` does not
exist, then `rename()`.

**Response:**

```json
{"RESPONSE": {"FROM": "/data/payloads/old.elf", "TO": "/data/payloads/new.elf"}}
```

**Errors:**

| Code | When |
|---|---|
| `INVALID_ARGS` (3) | Bad `from` or `to`; `from` is protected; `to` already exists. |
| `NOT_FOUND` (10) | `from` does not exist, or a parent folder of `to` does not. |
| `OPERATION_FAILED` (12) | Any other failure, such as moving across file systems (`EXDEV`). |

```sh
curl "http://192.168.1.50:2567/rename_path?from=/data/payloads/old.elf&to=/data/payloads/new.elf"
```

---

## `/make_dir`

Creates a folder and any missing folders on the way to it (`mkdir -p`).

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `path` | path | Required | Folder to create. Not `/`. |

**Response:** also when the folder already existed.

```json
{"RESPONSE": {"PATH": "/data/payloads/new"}}
```

**Errors:** `INVALID_ARGS` (3) for a bad path or `/`; `OPERATION_FAILED` (12)
when it is not a folder afterwards (for example a file is in the way).

```sh
curl "http://192.168.1.50:2567/make_dir?path=/data/payloads/new"
```

---

## `/copy_path`

Copies a file or a whole folder in the background, between file systems too
(a USB drive to `/user`, for example). Follow it with
[`/copy_status`](#copy_status).

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `from` | path | Required | File, folder or link to copy. |
| `to` | path | Required | The copy's full path, name included. Must not exist; missing folders on the way are made. |

**Behavior:** The sizes are added up first and checked against the free space.
Permissions are kept, links are copied as links, and devices and sockets are
skipped. A copy either finishes or leaves nothing: on an error or a cancel,
everything it wrote is removed again. Two jobs (copies, checksums, extractions
and downloads together) can run at once.

**Response:** the new copy, as in [`/copy_status`](#copy_status).

**Errors:** `INVALID_ARGS` (3) for a bad path, a `to` that exists, or a folder
copied into itself; `NOT_FOUND` (10) when `from` does not exist;
`LIMIT_REACHED` (11) with two jobs running; `OPERATION_FAILED` (12) when the
folder for `to` cannot be made.

```sh
curl "http://192.168.1.50:2567/copy_path?from=/mnt/usb0/mods&to=/data/mods"
```

---

## `/hash_file`

Works out a file's CRC32, MD5 and SHA-256 in the background. The result is in
[`/copy_status`](#copy_status) once the job is `done`.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `path` | path | Required | The file. |

**Response:** the new job, as in [`/copy_status`](#copy_status).

```sh
curl "http://192.168.1.50:2567/hash_file?path=/data/mods.zip"
```

---

## `/extract_zip`

Unpacks a ZIP archive in the background.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `from` | path | Required | The archive on the console. |
| `to` | path | Required | The folder to unpack into. Made when missing. |
| `overwrite` | bool | `false` | Replace files that are already there. Without it the job stops with an error at the first one. |

Names that would leave the folder are refused, and links are skipped and
counted.

**Response:** the new job, as in [`/copy_status`](#copy_status).

```sh
curl "http://192.168.1.50:2567/extract_zip?from=/data/mods.zip&to=/data/mods"
```

---

## `/fetch_url`

Downloads a file from the web, or from a PC on the network, straight to the
console.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `url` | text | Required | An `http://` or `https://` address, URL-encoded. |
| `to` | path | Required | The new file's full path. |
| `overwrite` | bool | `false` | Replace a file that is already there. |

**`https://` certificates are not checked.** The transfer is encrypted, but the
console does not prove who it is talking to, so do not run files fetched over a
network you do not trust without comparing their [checksum](#hash_file).

**Response:** the new job, as in [`/copy_status`](#copy_status).

```sh
curl --get "http://192.168.1.50:2567/fetch_url" --data-urlencode "url=http://192.168.1.10/mods.zip" -d to=/data/mods.zip
```

---

## `/copy_status`

The last 16 file jobs started since the payload was loaded, oldest first.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `id` | number | All jobs | Answer with this job alone. |

**Response:** `{COUNT, LIST}`, or a single entry with `id`.

| Key | Type | Meaning |
|---|---|---|
| `ID` | integer | Job number. |
| `KIND` | string | `copy`, `checksum`, `extract` or `download`. |
| `FROM`, `TO` | string | The paths. `FROM` is the web address of a download; `TO` is empty for a checksum. |
| `STATE` | string | `copying` (a copy) or `running` (the others), then `done`, `cancelled` or `error`. |
| `DONE`, `TOTAL` | integer | Bytes. `TOTAL` is 0 until the sizes are added up. |
| `FILES` | integer | Files finished. |
| `ERROR_TEXT` | string | Only with `error`: what went wrong. |
| `CRC32`, `MD5`, `SHA256` | string | Only on a finished checksum. |
| `LINKS_SKIPPED` | integer | Only on a finished extraction: links in the archive, which are not made. |

```json
{"RESPONSE": {"ID": 1, "KIND": "copy", "FROM": "/mnt/usb0/mods", "TO": "/data/mods", "STATE": "copying", "DONE": 104857600, "TOTAL": 1073741824, "FILES": 12}}
```

**Errors:** `NOT_FOUND` (10) when there is no job with that `id`.

---

## `/copy_cancel`

Stops a file job of any kind and removes what it had written.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `id` | number | Required | The copy. One that already ended is left alone. |

**Response:** the copy, as in [`/copy_status`](#copy_status). It turns
`cancelled` a moment later.

**Errors:** `INVALID_ARGS` (3) without `id`; `NOT_FOUND` (10).

---

## `/find_files`

Searches a folder and everything below it by name.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `name` | text | Required | Part of the name, case ignored. With `*` or `?` it must match the whole name (`*.pkg`). |
| `path` | path | Optional, default `/` | Where to look. |
| `max` | number | 200 | Most results, up to 1000. |

**Response:** `PATH`, `COUNT`, `SEARCHED` (entries looked at), `COMPLETE` and
`LIST`, whose entries have `PATH`, `TYPE`, `SIZE`, `MTIME` and `MODE` as in
[`/list_dir`](#list_dir). `COMPLETE` is `false` when the search stopped at
`max` results or after 15 seconds. Links are listed but not followed.

```json
{"RESPONSE": {"PATH": "/data", "COUNT": 1, "SEARCHED": 412, "COMPLETE": true, "LIST": [
  {"PATH": "/data/pkg/example.pkg", "TYPE": "file", "SIZE": 102400, "MTIME": 1766150000, "MODE": 511}
]}}
```

**Errors:** `INVALID_ARGS` (3) for a bad path or no `name`; `NOT_FOUND` (10) or
`OPERATION_FAILED` (12) when `path` cannot be read.

```sh
curl "http://192.168.1.50:2567/find_files?path=/data&name=*.pkg"
```

---

## `/path_size`

Adds up the size of a folder, or gives a file's.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `path` | path | Required | File or folder. |

**Response:** `PATH`, `SIZE` (bytes), `FILES`, `FOLDERS` and `COMPLETE`
(`false` when it gave up after 15 seconds, so the numbers are a minimum).

```json
{"RESPONSE": {"PATH": "/data/mods", "SIZE": 1073741824, "FILES": 96, "FOLDERS": 7, "COMPLETE": true}}
```

**Errors:** as [`/find_files`](#find_files).

---

## `/set_mode`

Changes permissions (`chmod`).

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `path` | path | Required | File or folder. Not a [protected path](#protected-paths) or a link. |
| `mode` | octal | Required | `0777`, `644`, up to `7777`. Always octal. |
| `recursive` | bool | false | Everything inside a folder too. Links are skipped. |

**Response:**

```json
{"RESPONSE": {"PATH": "/data/mods", "MODE": 511, "CHANGED": 104}}
```

**Errors:** `INVALID_ARGS` (3) for a bad path or mode; `NOT_FOUND` (10);
`OPERATION_FAILED` (12) when some could not be changed, with how many and the
first reason.

```sh
curl "http://192.168.1.50:2567/set_mode?path=/data/mods&mode=0777&recursive=1"
```
