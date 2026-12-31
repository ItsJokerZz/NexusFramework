# System information and control

Console identity, firmware, temperatures and load, installed titles,
network, storage and users; and control: fan threshold, buzzer,
notifications, launching titles and URIs, power state, closing the running
app, logging and the browser cache.

Handlers: `source/commands/system.cpp` (console data from
`source/utils/system.cpp`). Routes: `source/http/router.cpp`.

## Conventions on this page

- Every route accepts `GET` or `POST` (`HEAD` is treated as `GET`). Parameters
  come from the query string, a form body or a JSON body.
- Every JSON answer is `{"RESPONSE": <data>}`. Failures are also HTTP 200:
  `{"RESPONSE": {"ERROR": <code>, "MESSAGE": "...", "DETAIL": "..."}}`.
  `DETAIL` is present when the handler gave one.
- **Connect**: a library caller (`X-Nexus-Library` header or `library=1`) must
  have called [`/connect`](connection.md#connect) first, else `NOT_CONNECTED`
  (1). Raw callers are never gated.
- **Target lock**: the route has the router's `TARGET` flag and waits up to 10
  seconds for the daemon-wide target lock, then answers `TARGET_BUSY` (7).
- Parameter formats:
  - **text**: free text. A `+` in the query string or a form body is read as
    a space; send `%2B` for a literal plus. JSON bodies are taken as is.
  - **string**: taken literally (`+` stays `+`).
  - **bool**: `1`, `true`, `yes` or `on` (any case) is true, any other
    non-empty value is false, absent means the default.
- Examples use fake values. `IDPS`, `PSID`, MAC addresses, SSIDs and user
  names identify a console or a person; do not publish real ones.

| Route | Connect | Target lock | Process selector | Platforms |
|---|---|---|---|---|
| [`/get_sys_info`](#get_sys_info) | Yes | No | No | PS4, PS5 |
| [`/get_sys_ids`](#get_sys_ids) | Yes | No | No | PS4, PS5 |
| [`/get_console_name`](#get_console_name) | Yes | No | No | PS4, PS5 |
| [`/get_fw_version`](#get_fw_version) | Yes | No | No | PS4, PS5 |
| [`/get_sys_type`](#get_sys_type) | Yes | No | No | PS4, PS5 |
| [`/get_sys_model`](#get_sys_model) | Yes | No | No | PS4, PS5 |
| [`/get_disk_info`](#get_disk_info) | Yes | No | No | PS4, PS5 |
| [`/get_temperature`](#get_temperature) | Yes | No | No | PS4, PS5 |
| [`/get_username`](#get_username) | Yes | No | No | PS4, PS5 |
| [`/get_sys_uptime`](#get_sys_uptime) | Yes | No | No | PS4, PS5 |
| [`/get_sys_freq`](#get_sys_freq) | Yes | No | No | PS4, PS5 |
| [`/get_sys_ip`](#get_sys_ip) | Yes | No | No | PS4, PS5 |
| [`/get_sys_stats`](#get_sys_stats) | Yes | No | No | PS4, PS5 |
| [`/get_app_list`](#get_app_list) | Yes | No | No | PS4, PS5 (different param keys) |
| [`/get_app_icon`](#get_app_icon) | Yes | No | No | PS4, PS5 |
| [`/get_net_info`](#get_net_info) | Yes | No | No | PS4, PS5 |
| [`/get_storage`](#get_storage) | Yes | No | No | PS4, PS5 |
| [`/get_users`](#get_users) | Yes | No | No | PS4, PS5 |
| [`/fan_threshold`](#fan_threshold) | Yes | No | No | PS4, PS5 (different ranges) |
| [`/ring_buzzer`](#ring_buzzer) | Yes | No | No | PS4, PS5 |
| [`/set_led`](#set_led) | Yes | No | No | PS4, PS5 |
| [`/send_notify`](#send_notify) | Yes | No | No | PS4, PS5 (PS5 has more options) |
| [`/launch_app`](#launch_app) | Yes | No | No | PS4, PS5 |
| [`/launch_uri`](#launch_uri) | Yes | No | No | PS4, PS5 (where the firmware has it) |
| [`/system_state`](#system_state) | Yes | No | No | PS4, PS5 |
| [`/registry`](#registry) | Yes | No | No | PS4, PS5 |
| [`/exit_app`](#exit_app) | Yes | Yes | No (always the running app) | PS4, PS5 |
| [`/log_message`](#log_message) | Yes | No | No | PS4, PS5 |
| [`/clear_web_cache`](#clear_web_cache) | Yes | No | No | PS4, PS5 (PS5 removes more) |

---

## Console information

The identity values (`IDPS`, `PSID`, name, firmware, type, model) are read once
when the payload starts. Everything else is read on each call. None of these
routes take parameters, and none of them return an error from the handler: a
value the console will not give comes back empty, zero, or with the
placeholder noted below.

### `/get_sys_info`

Everything below in one object.

| Key | Type | Same as |
|---|---|---|
| `IDPS` | string | [`/get_sys_ids`](#get_sys_ids) |
| `PSID` | string | [`/get_sys_ids`](#get_sys_ids) |
| `NAME` | string | [`/get_console_name`](#get_console_name) |
| `FW` | string | [`/get_fw_version`](#get_fw_version) |
| `TYPE` | string | [`/get_sys_type`](#get_sys_type) |
| `MODEL` | string | [`/get_sys_model`](#get_sys_model) |
| `USER` | string | [`/get_username`](#get_username) |
| `UPTIME` | string | [`/get_sys_uptime`](#get_sys_uptime) |
| `IP` | string | [`/get_sys_ip`](#get_sys_ip) |
| `CPU_FREQ` | string | [`/get_sys_freq`](#get_sys_freq) |
| `TEMPS` | object | [`/get_temperature`](#get_temperature) |
| `DISK` | object | [`/get_disk_info`](#get_disk_info) |

```json
{"RESPONSE": {
  "IDPS": "XXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXX",
  "PSID": "XXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXX",
  "NAME": "PS5-000",
  "FW": "4.03",
  "TYPE": "CEX",
  "MODEL": "CFI-1000A",
  "USER": "Player1",
  "UPTIME": "0D 3H 12M 5S",
  "IP": "192.168.1.50",
  "CPU_FREQ": "3.50",
  "TEMPS": {"CPU": 48, "SOC": 52},
  "DISK": {"%": "42", "TOTAL": "667.25 GB", "USED": "280.24 GB", "FREE": "387.01 GB"}
}}
```

```sh
curl "http://192.168.1.50:2567/get_sys_info"
```

### `/get_sys_ids`

The console's IDPS and OpenPSID, each 16 bytes as 32 uppercase hex digits.

```json
{"RESPONSE": {"IDPS": "XXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXX", "PSID": "XXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXX"}}
```

```sh
curl "http://192.168.1.50:2567/get_sys_ids"
```

### `/get_console_name`

The console's system name, as set in its settings.

```json
{"RESPONSE": "PS5-000"}
```

```sh
curl "http://192.168.1.50:2567/get_console_name"
```

### `/get_fw_version`

The firmware version as `major.minor` (`"4.03"`, `"11.00"`).

```json
{"RESPONSE": "11.00"}
```

```sh
curl "http://192.168.1.50:2567/get_fw_version"
```

### `/get_sys_type`

`"CEX"` (retail), `"DEX"` (development kit) or `"TEST"` (testing kit), decided
by which debug libraries exist in `/system/priv/lib`.

```json
{"RESPONSE": "CEX"}
```

```sh
curl "http://192.168.1.50:2567/get_sys_type"
```

### `/get_sys_model`

The hardware model name, cut to its first 9 characters.

```json
{"RESPONSE": "CUH-7216B"}
```

```sh
curl "http://192.168.1.50:2567/get_sys_model"
```

### `/get_disk_info`

Space on the file system mounted at `/user`.

| Key | Type | Meaning |
|---|---|---|
| `%` | string | Percent used, rounded, as a whole number (`"42"`). |
| `TOTAL` | string | Size, formatted with two decimals and a unit (`B`, `KB`, `MB`, `GB`, `TB`, base 1024). |
| `USED` | string | `TOTAL` minus `FREE`. |
| `FREE` | string | Space available to unprivileged users (`f_bavail`). |

Every value is an empty string when the file system cannot be read. For exact
byte counts of every mount, use [`/get_storage`](#get_storage).

```json
{"RESPONSE": {"%": "42", "TOTAL": "667.25 GB", "USED": "280.24 GB", "FREE": "387.01 GB"}}
```

```sh
curl "http://192.168.1.50:2567/get_disk_info"
```

### `/get_temperature`

Temperatures in whole degrees Celsius (integers; 0 when a sensor did not
answer).

| Key | Type | Meaning |
|---|---|---|
| `CPU` | integer | See the note below. |
| `SOC` | integer | See the note below. |

```json
{"RESPONSE": {"CPU": 48, "SOC": 52}}
```

> **Known issue:** `system_info::get_temperatures()` returns `{soc, cpu}`,
> but the handler labels the first value `CPU` and the second `SOC`. As the
> code stands, `CPU` holds the SoC sensor reading and `SOC` holds the CPU
> reading. The same applies to `TEMPS` in `/get_sys_info` and `/get_sys_stats`.

```sh
curl "http://192.168.1.50:2567/get_temperature"
```

### `/get_username`

The name of the foreground user (the one holding the controller), or
`"UNKNOWN"` when there is none. For every signed-in user, use
[`/get_users`](#get_users).

```json
{"RESPONSE": "Player1"}
```

```sh
curl "http://192.168.1.50:2567/get_username"
```

### `/get_sys_uptime`

Time since the console booted (its monotonic clock), as `"<d>D <h>H <m>M <s>S"`.
The payload's own uptime is [`/status`](connection.md#status).

```json
{"RESPONSE": "0D 3H 12M 5S"}
```

```sh
curl "http://192.168.1.50:2567/get_sys_uptime"
```

### `/get_sys_freq`

The CPU clock in GHz, two decimals, as a string.

```json
{"RESPONSE": "1.60"}
```

```sh
curl "http://192.168.1.50:2567/get_sys_freq"
```

### `/get_sys_ip`

The console's IPv4 address, or `"IP NOT FOUND"` when the network library does
not report one.

```json
{"RESPONSE": "192.168.1.50"}
```

```sh
curl "http://192.168.1.50:2567/get_sys_ip"
```

### `/get_sys_stats`

CPU load, thread count, memory use and temperatures. Meant to be polled.

| Key | Type | Meaning |
|---|---|---|
| `CPU.AVERAGE` | number | Mean load of the cores that could be measured, percent. |
| `CPU.CORES` | array of 8 numbers | Load per core, percent (0-100). |
| `THREADS` | integer | Threads in the system-wide CPU usage table (0 when it could not be read). |
| `RAM.USED`, `RAM.TOTAL` | integer | System memory, MB (0 when unavailable). |
| `VRAM.USED`, `VRAM.TOTAL` | integer | Video memory, MB (0 when unavailable). |
| `TEMPS` | object | As [`/get_temperature`](#get_temperature), including its known issue. |

**Notes:**

- Load is measured between two calls: each core's load is 100% minus the
  share of time its idle thread ran since the previous call. The first call
  after the payload starts reports 0 for every core.
- The previous sample is shared by every caller. Two clients polling at once
  each see the load over the interval since the other's last call.

```json
{"RESPONSE": {
  "CPU": {"AVERAGE": 23.4, "CORES": [31.0, 18.2, 25.7, 20.1, 22.9, 27.3, 19.8, 22.2]},
  "THREADS": 812,
  "RAM": {"USED": 3120, "TOTAL": 5056},
  "VRAM": {"USED": 1480, "TOTAL": 3072},
  "TEMPS": {"CPU": 48, "SOC": 52}
}}
```

```sh
curl "http://192.168.1.50:2567/get_sys_stats"
```

---

## Installed titles

### `/get_app_list`

Every installed title: one entry per folder in `/user/appmeta` (except
`addcont` and `external`, and names that are not title ids), sorted by title
id.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `details` | bool | Optional, default `true` | `false` skips reading every title's param file, so entries carry only `TID` and `ICON`. Much faster on large libraries. |

**Response:**

| Key | Type | Meaning |
|---|---|---|
| `COUNT` | integer | Number of entries. |
| `LIST[].TID` | string | Title id. |
| `LIST[].ICON` | bool | `icon0.png` exists for it (fetch with [`/get_app_icon`](#get_app_icon)). |
| `LIST[].NAME` | string | Title name (only with `details`). Empty when the param file does not say. |
| `LIST[].VERSION` | string | Version (only with `details`). |

**PS4 / PS5:** PS4 reads `TITLE` and `APP_VER` (falling back to `VERSION`).
PS5 reads `titleName` and `contentVersion`, falling back to `TITLE` and
`VERSION`.

```json
{"RESPONSE": {"COUNT": 2, "LIST": [
  {"TID": "CUSA00001", "ICON": true, "NAME": "Example Game", "VERSION": "01.02"},
  {"TID": "PPSA00002", "ICON": true, "NAME": "Another Game", "VERSION": "01.000.000"}
]}}
```

**Errors:** `OPERATION_FAILED` (12) when `/user/appmeta` cannot be opened.

```sh
curl "http://192.168.1.50:2567/get_app_list?details=0"
```

### `/get_app_icon`

A title's `icon0.png`, sent as an image so a browser can show it directly.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `tid` | string | Optional, default the running app's title id | Title id. Uppercased before use. Letters, digits and `_` only, at most 32 characters. |
| `titleId` | string | Optional | Older name for `tid`, used when `tid` is absent. |

**Response:** binary, not JSON.

| Header | Value |
|---|---|
| `Content-Type` | `image/png` |
| `Content-Disposition` | `attachment; filename="<TID>_icon0.png"` |
| `Content-Length` | File size |

With no title id and no game running, the default is the home screen's title
id, which normally has no icon in `/user/appmeta` (`NOT_FOUND`).

**Errors:**

| Code | When |
|---|---|
| `INVALID_ARGS` (3) | The title id has characters other than letters, digits and `_`, or is too long. |
| `NOT_FOUND` (10) | `/user/appmeta/<TID>/icon0.png` cannot be opened. |
| `OPERATION_FAILED` (12) | The file is empty or larger than 64 MB. |

```sh
curl -o icon0.png "http://192.168.1.50:2567/get_app_icon?tid=CUSA00001"
```

---

## Network, storage, users

### `/get_net_info`

What the network control library reports about the current connection. Each
key is present only when the console answered for it.

**Parameters:** none.

| Key | Type | Meaning |
|---|---|---|
| `DEVICE` | string | `"wired"` or `"wireless"`. |
| `CONNECTED` | bool | Link state is up. |
| `MAC` | string | Interface MAC, `"AA:BB:CC:DD:EE:FF"`. |
| `MTU` | integer | MTU. |
| `IP_CONFIG` | string | `"dhcp"`, `"static"` or `"pppoe"`. |
| `IP`, `NETMASK`, `GATEWAY`, `DNS1`, `DNS2` | string | IPv4 settings (omitted when empty). |
| `HOSTNAME` | string | DHCP host name (omitted when empty). |
| `SSID` | string | Wireless only. |
| `BSSID` | string | Wireless only. Access point MAC. |
| `RSSI_DBM` | integer | Wireless only. Signal strength in dBm. |
| `SIGNAL` | integer | Wireless only. Signal strength in percent. |
| `CHANNEL` | integer | Wireless only. |

```json
{"RESPONSE": {
  "DEVICE": "wireless", "CONNECTED": true, "MAC": "00:00:5E:00:53:01", "MTU": 1500,
  "IP_CONFIG": "dhcp", "IP": "192.168.1.50", "NETMASK": "255.255.255.0",
  "GATEWAY": "192.168.1.1", "DNS1": "192.168.1.1",
  "SSID": "ExampleNet", "BSSID": "00:00:5E:00:53:02", "RSSI_DBM": -55, "SIGNAL": 78, "CHANNEL": 36
}}
```

**Errors:** none from the handler (an empty object when nothing answered).

```sh
curl "http://192.168.1.50:2567/get_net_info"
```

### `/get_storage`

Every mounted file system with its size: the internal drive's partitions, USB
drives, the disc.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `all` | bool | Optional, default `false` | Also list the per-app sandbox mounts under `/mnt/sandbox/` (hundreds of them, repeating the real mounts). |

**Response:**

| Key | Type | Meaning |
|---|---|---|
| `COUNT` | integer | Number of entries. |
| `LIST[].MOUNT` | string | Mount point. |
| `LIST[].DEVICE` | string | Mounted-from device or source. |
| `LIST[].TYPE` | string | File system type. |
| `LIST[].TOTAL` | integer | Size in bytes. |
| `LIST[].FREE` | integer | Bytes available to unprivileged users. |
| `LIST[].READ_ONLY` | bool | Mounted read-only. |

```json
{"RESPONSE": {"COUNT": 2, "LIST": [
  {"MOUNT": "/user", "DEVICE": "/dev/ssd0.user", "TYPE": "ufs", "TOTAL": 716455084032, "FREE": 415536197632, "READ_ONLY": false},
  {"MOUNT": "/mnt/usb0", "DEVICE": "/dev/da0x0.lv0", "TYPE": "exfatfs", "TOTAL": 64017399808, "FREE": 52183121920, "READ_ONLY": false}
]}}
```

**Errors:** `OPERATION_FAILED` (12) when `getfsstat` fails.

```sh
curl "http://192.168.1.50:2567/get_storage"
```

### `/get_users`

The signed-in users (up to four) and which one is in the foreground.

**Parameters:** none.

| Key | Type | Meaning |
|---|---|---|
| `COUNT` | integer | Number of signed-in users. |
| `LIST[].ID` | integer | User id. |
| `LIST[].ID_HEX` | string | The same id as 8 uppercase hex digits (the form used in paths such as `/user/home/<id>`). |
| `LIST[].NAME` | string | User name. |
| `LIST[].FOREGROUND` | bool | This user holds the controller. |

```json
{"RESPONSE": {"COUNT": 1, "LIST": [
  {"ID": 268435456, "ID_HEX": "10000000", "NAME": "Player1", "FOREGROUND": true}
]}}
```

**Errors:** `OPERATION_FAILED` (12) when the user service does not answer
(`DETAIL` has its error code).

```sh
curl "http://192.168.1.50:2567/get_users"
```

---

## Control

### `/fan_threshold`

Reads, and with `limit=` sets, the temperature at which the fan speeds up.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `limit` | decimal integer, degrees C | Optional | New threshold. Clamped into `MIN`..`MAX` (out-of-range values are not refused). Without it, the route only reads. |

**PS4 / PS5:**

| | `DEFAULT` | `MIN` | `MAX` |
|---|---|---|---|
| PS4 | 79 | 40 | 79 |
| PS5 | 91 | 50 | 95 |

**Response** (for a read and after a set):

| Key | Type | Meaning |
|---|---|---|
| `CURRENT` | integer | The threshold. Read from the fan controller when `READ` is true; otherwise the last value set through this route since boot, or else `DEFAULT`. |
| `DEFAULT`, `MIN`, `MAX` | integer | See the table above. |
| `READ` | bool | The fan controller answered the read. |
| `SETTINGS` | string | Only when `READ`: the controller's 28-byte settings block as 56 uppercase hex digits (the threshold is byte 5). |

```json
{"RESPONSE": {"CURRENT": 65, "DEFAULT": 79, "MIN": 40, "MAX": 79, "READ": true,
  "SETTINGS": "00000000004100000000000000000000000000000000000000000000"}}
```

**Errors:**

| Code | When |
|---|---|
| `INVALID_ARGS` (3) | `limit` is not a whole decimal number (`DETAIL` gives the range). |
| `OPERATION_FAILED` (12) | `/dev/icc_fan` cannot be opened, or the console refused the new value (`DETAIL` gives the errno or ICC result). |

**Notes:**

- The setting lasts until reboot. The last value set is remembered in
  `/data/NexusFramework/fan.txt`, and ignored after a reboot.
- A set writes back the controller's other settings unchanged. When they
  could not be read first, it has to send zeros for them, which can make the
  fan rev up and settle again.
- A low threshold makes the fan run harder and wear faster; a high one lets
  the console run hotter.

```sh
curl "http://192.168.1.50:2567/fan_threshold?limit=65"
```

### `/ring_buzzer`

Sounds the console's buzzer.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `type` | integer | Required | `-1` rings continuously, `0` stops, `1`..`10` beeps that many times. |
| `gap` | integer | Optional, default 120 | Milliseconds from one beep to the next, 50 to 1000. |

`type` is parsed with C `strtoll` base 0: decimal, `0x` hex, and a leading
zero means octal (`010` is 8). This differs from the other number parameters.

**Response:** `"Action completed successfully."`, sent after the last beep.
`type=10` therefore holds the request for about a second. `type=3` without a
`gap` plays the console's own triple beep, the one heard when there is no disc
to eject.

**Errors:** `INVALID_ARGS` (3) when `type` is missing, or `type` or `gap` is not
a number or out of range.

**Note:** `-1` keeps ringing until a request with `type=0`.

```sh
curl "http://192.168.1.50:2567/ring_buzzer?type=3"
```

### `/set_led`

Shows one of the front light's own states. The console has no call for a free
colour, only for these.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `state` | name | Required | `on` (running), `standby` (rest mode), `standby_boot` (waking), `standby_shutdown` (going to rest) or `shutdown` (turning off). |

Only the light changes, not the power state. The console sets it again itself
at the next power change; `state=on` puts it back sooner.

**Response:** `"Action completed successfully."`

**Errors:** `INVALID_ARGS` (3) for an unknown state; `OPERATION_FAILED` (12)
when the console refuses, or on a firmware without the call.

```sh
curl "http://192.168.1.50:2567/set_led?state=standby"
```

### `/send_notify`

Shows a notification on the console.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `msg` | text | Required | The message. |
| `sub` | text | Optional | Second line, under the message. |
| `icon` | text | Optional, default the payload's logo | An image path on the console, an `http://` or `https://` image, or one of the console's own icons by name: see [Icons](#notification-icons). A path that does not exist shows no icon of its own. |
| `action` | text | Optional, with `uri` | PS5 only: label of a button on the toast. |
| `uri` | text | Optional, with `action` | PS5 only: deep link the button opens. |

`action` and `uri` must be given together or not at all, on both consoles.

**PS4 / PS5:**

- PS5 sends a native toast with an icon and an optional button. Its upper line
  is small and its lower line large. With `sub`, `msg` is the upper line and
  `sub` the lower. Without it, `msg` is the lower line, under the payload's name
  and version. If the toast is refused (for example a malformed deep link), it
  falls back to the kernel notification with the text only.
- PS4 shows the system popup: `msg`, plus `sub` on a second line when given,
  with the icon. `action` and `uri` are checked for pairing but not used.

**Response:** `"Action completed successfully."`

**Errors:**

| Code | When |
|---|---|
| `INVALID_ARGS` (3) | `msg` missing, or only one of `action` / `uri` given. |
| `OPERATION_FAILED` (12) | The console refused the notification. |

```sh
curl --get "http://192.168.1.50:2567/send_notify" \
  --data-urlencode "msg=Hello from NexusFramework" \
  --data-urlencode "sub=Second line" \
  --data-urlencode "icon=trophies"
```

#### Notification icons

Both consoles carry their own set of icons. These names work on either one: a
PS4 takes the PS5 name and the other way round.

| Name | PS4 texture |
|---|---|
| `system` | `tex_icon_system` |
| `no_operation_allowed` | `tex_icon_ban` |
| `notification` | `tex_default_icon_notification` |
| `messages` | `tex_default_icon_message` |
| `friend` | `tex_default_icon_friend` |
| `trophies` | `tex_default_icon_trophy` |
| `download` | `tex_default_icon_download` |
| `upload` | `tex_default_icon_upload_16_9` |
| `online_storage` | `tex_default_icon_cloud_client` |
| `history` | `tex_default_icon_activity` |
| `share_play` | `tex_default_icon_shareplay`, `tex_icon_shareplay` |
| `share_screen` | `tex_default_icon_share_screen` |
| `information` | `tex_default_icon_tips` |
| `date` | `tex_default_icon_events` |
| `people` | `tex_default_icon_community`, `tex_default_icon_team` |
| `tournament` | `tex_default_icon_tournament` |
| `game` | `tex_default_icon_game` |
| `ps_plus` | `tex_default_icon_psplus`, `tex_icon_psplus_toast` |
| `person` | `tex_default_avatar` |
| `capture_still` | `tex_icon_capture` |
| `video` | `tex_icon_start_rec` |
| `broadcast` | `tex_icon_broadcast` |
| `broadcast_live` | `tex_icon_live_start` |
| `party` | `tex_icon_party` |
| `family` | `tex_icon_family` |
| `network` | `tex_icon_connect` |
| `ps_now` | `tex_icon_psnow_toast` |
| `mic` | `tex_audio_device_mic`, `tex_device_mic` |
| `psvr` | `tex_audio_device_morpheus`, `tex_device_morpheus` |
| `battery_empty` | `tex_device_battery_0` |
| `battery_low` | `tex_device_battery_1` |
| `battery_half` | `tex_device_battery_2` |
| `battery_full` | `tex_device_battery_3` |
| `battery_unknown` | `tex_device_battery_nocharge` |
| `ps5_wireless_controller` | `tex_device_controller` |
| `keyboard` | `tex_device_keyboard` |
| `psmove` | `tex_device_move` |
| `psvr_aimcontroller` | `tex_device_blaster` |
| `remote_controller` | `tex_device_remote` |
| `smartphone_tablet` | `tex_device_comp_app` |
| `trophy_grade4_bronze` | `tex_morpheus_trophy_bronze` |
| `trophy_grade3_silver` | `tex_morpheus_trophy_silver` |
| `trophy_grade2_gold` | `tex_morpheus_trophy_gold` |
| `trophy_grade1_platinum` | `tex_morpheus_trophy_platinum` |

Each console also takes the rest of its own set:

- **PS4**: any other texture in its notification resource (`tex_...`, or the
  full `cxml://psnotification/tex_...`), such as `tex_audio_device_headphone`, `tex_audio_device_headset`, `tex_default_icon_lfps`, `tex_default_icon_smaps`, `tex_device_headphone`, `tex_device_headset`, `tex_device_jedi_usb`, `tex_device_mouse`, `tex_device_omit`, `tex_icon_champions_league`, `tex_icon_countdown`, `tex_icon_event_toast`, `tex_icon_live_prohibited`, `tex_icon_loading`, `tex_icon_loading_16_9`, `tex_icon_parental`, `tex_icon_parental_less15min`, `tex_icon_parental_over`, `tex_icon_stop_rec`.
  Another plugin's texture works by its full `cxml://` address.
- **PS5**: any other icon id of its interface, such as `accessibility`,
  `add_friend`, `controller_key_ps`, `error_critical`, `favorite`,
  `game_help`, `home`, `lock`, `music`, `ps5`, `power`, `settings`, `storage`,
  `usb_storage` and `voice_command`.

A PS4 texture with no PS5 match shows the payload's logo on the PS5, and so
does an unmatched PS5 name on the PS4. The names come from the 11.00 (PS4) and
6.00 (PS5) system files; a firmware that lacks one shows an empty icon.

### `/launch_app`

Starts an installed title for the foreground user, skipping the system update
check. Crash reports are on, as when it is started from the home screen: if the
title crashes, the console shows its error screen.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `tid` | string | Required | Title id, e.g. `CUSA00001`. Used as given (not uppercased). |

**PS4 / PS5:** PS4 calls `sceLncUtilLaunchApp`, PS5
`sceSystemServiceLaunchApp`.

**Response:** `"Action completed successfully."`

**Errors:**

| Code | When |
|---|---|
| `INVALID_ARGS` (3) | `tid` missing. |
| `OPERATION_FAILED` (12) | The launch call returned an error. `DETAIL` has the console's error code: `"the console refused to launch CUSA00001 (0x...; is it installed?)"`. |

```sh
curl "http://192.168.1.50:2567/launch_app?tid=CUSA00001"
```

### `/launch_uri`

Opens a system deep link through the home screen, for the foreground user.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `uri` | text | Required | The URI to open. URL-encode it, and send a literal `+` as `%2B`. |

**Response:** `"Action completed successfully."`

**Errors:**

| Code | When |
|---|---|
| `INVALID_ARGS` (3) | `uri` missing. |
| `OPERATION_FAILED` (12) | This firmware does not have `sceShellUIUtilLaunchByUri` (resolved at startup), or the call returned an error (`DETAIL`: `"the console refused the URI (0x...)"`). |

```sh
curl --get "http://192.168.1.50:2567/launch_uri" --data-urlencode "uri=<deep link>"
```

### `/system_state`

Puts the console into rest mode, reboots it, turns it off, or ejects the disc.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `action` | string | Required | `standby`, `reboot`, `turnoff` or `eject` (exact, lowercase). |

**Response:** `"Action completed successfully."`, sent after the state change
was requested. On `reboot` and `turnoff` the console may go down before the
answer arrives; treat a dropped connection as expected.

**Errors:**

| Code | When |
|---|---|
| `INVALID_ARGS` (3) | `action` missing, or not one of the four. |
| `OPERATION_FAILED` (12) | The state call returned an error (`DETAIL`: `"the console refused reboot (0x...)"`). |

**Dangers:**

- Unsaved progress in the running game is lost.
- The route does not take the target lock and does not wait for other
  commands: an upload, dump or debugger session in progress is cut off.
- The payload does not survive a reboot or power-off and has to be sent again.

```sh
curl "http://192.168.1.50:2567/system_state?action=reboot"
```

### `/registry`

Reads or writes one of the console's own settings.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `key` | hex | Required | The setting's 32-bit number. |
| `type` | string | `int` | `int` or `string`. |
| `value` | number or text | | Writes this value. Without it the setting is only read. |

Settings that can hold an account, a passcode or a network password are refused,
for reading too.

**Response:** `KEY`, `TYPE` and `VALUE`, read back after a write.

**Errors:** `INVALID_ARGS` (3) for a bad or refused key, type or value;
`NOT_FOUND` (10) when there is no such setting of that type;
`OPERATION_FAILED` (12) when a write is refused.

**Danger:** a wrong value can keep the console from starting. Note the old value
first, and write only settings you know.

```sh
curl "http://192.168.1.50:2567/registry?key=0x02000000&type=int"
```

### `/exit_app`

Closes the running game or app (SIGKILL). It takes no process selector: it
always acts on the running app, and refuses the home screen and system
daemons.

**Parameters:** none.

**Response:** `"Action completed successfully."` once the signal was sent.

**Errors:**

| Code | When |
|---|---|
| `NO_OPEN_APP` (4) | No game or app is running, the running app is the home screen or a daemon (its param file says `CATEGORY` `gdd`), or it exited before the signal (`ESRCH`). |
| `OPERATION_FAILED` (12) | `kill()` was refused (`DETAIL`: `"kill(<pid>, SIGKILL) refused: <errno text>"`). |
| `TARGET_BUSY` (7) | Another target command held the lock for 10 seconds. |

**Note:** Unlike [`/kill_process`](processes.md#kill_process), this does not
release a trace first. If the app is held stopped by
[`/suspend_process`](processes.md#suspend_process) or the debugger, the kill
only takes effect once that trace is released (`/resume_process`,
`/debug_detach` or `/disconnect`).

```sh
curl "http://192.168.1.50:2567/exit_app"
```

### `/log_message`

Writes a line to the payload's log: the kernel log (readable on ports
7000/7001) and `/data/NexusFramework/log.txt`.

| Parameter | Format | Required / default | Meaning |
|---|---|---|---|
| `msg` | text | Required | The line. Written as is (a `%` is safe). |

**Response:** `"Action completed successfully."`

**Errors:** `INVALID_ARGS` (3) when `msg` is missing.

```sh
curl --get "http://192.168.1.50:2567/log_message" --data-urlencode "msg=checkpoint reached"
```

### `/clear_web_cache`

Deletes the console browser's offline page cache (HTML5 Application Cache)
for every user, so pages such as a locally hosted menu are fetched fresh. The
running browser keeps its old copy until it is closed.

**Parameters:** none.

**What is removed:** under each `/user/home/<user>/webkit` and
`/user/home/<user>/browser` (up to 6 folders deep, links not followed), every
file whose name starts with `ApplicationCache.db` (including its `-wal`,
`-shm` and `-journal` companions).

**PS5 only:** also the whole `/user/home/<user>/webkit/shell` folder, which
takes the browser's other saved site data (cookies, local storage) with it.

**Response:**

| Key | Type | Meaning |
|---|---|---|
| `COUNT` | integer | Files removed. |
| `REMOVED` | array of strings | Paths removed. On PS5 the shell folder is one entry, `"<path> (<n> files)"`. |
| `FAILED` | array of strings | `"<path>: <reason>"` for each file that could not be removed. |

```json
{"RESPONSE": {"COUNT": 2,
  "REMOVED": ["/user/home/XXXXXXXX/webkit/ApplicationCache.db", "/user/home/XXXXXXXX/webkit/ApplicationCache.db-wal"],
  "FAILED": []}}
```

**Errors:** `OPERATION_FAILED` (12) when `/user/home` cannot be opened.
Individual failures do not fail the request; they are listed in `FAILED`.

```sh
curl "http://192.168.1.50:2567/clear_web_cache"
```
