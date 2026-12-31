# NexusFramework

<p align="center">
  <b>A cross-generation remote management framework for PlayStation 4 and PlayStation 5 systems.</b>
</p>

<p align="center">
  <img src="https://img.shields.io/badge/Standard%202.0-512BD4?logo=dotnet&logoColor=white" />
  <img src="https://img.shields.io/badge/Platform-PS4%20%7C%20PS5-0037AE?logo=playstation&logoColor=white" />
  <img src="https://img.shields.io/badge/Status-Early%20Build-FF0055" />
</p>

---

## ✨ Overview

**NexusFramework** is a payload for jailbroken PS4 and PS5 consoles that exposes the console over the network, plus a .NET library for driving it from a PC.

- **HTTP/JSON API** on port **2567**: system info and control, processes, memory, kernel memory, files, module and ELF injection, remote calls, function hooks, memory scanning and a full debugger (conditional breakpoints, watchpoints, step into/over/out, registers, crash dumps).
- **Web UI** on port **80**: open `http://<console-ip>/` in any browser, including the console's own. The console's browser keeps an offline copy with your saved payloads and the framework itself, so it can send them, or start the framework again, while nothing is running.
- **Discovery**: finds the other consoles on the network and shows which ones run the framework.
- **Files**: browse, search, edit, copy, upload and download, with sizes, permissions and checksums; unpack ZIP files and fetch files from the web on the console itself.
- **Payloads and packages**: send payloads to the console's loader, install packages from a link or a file, and uninstall titles.
- **ps4debug, ps5debug and Frame4 tools** (PS4 Cheater, Reaper Studio and others) connect as they are: the payload [answers their protocols](docs/ps4debug.md).
- **Startup commands**: load plugins, set the fan or run any other command when the framework or a chosen game starts.
- **Allowed devices**: limit the framework to the addresses you name.
- **Assembler and disassembler**: read code as text and patch it by typing instructions, in the web UI or through the API.
- **Kernel log** stream on port **7000** (raw) and **7001** (HTTP).
- **Console Manager** for Windows: finds and saves your consoles, and drives everything above from one desktop app.
- **.NET library** (.NET Standard 2.0) wrapping the whole API with typed results and exceptions.

---

## 🚀 Getting Started

Before using the framework, the payload must be running on the console. Builds are `nexus-ps4.elf` and `nexus-ps5.elf`.

### 🎮 PlayStation 4
- Use **nexHEN**, which can autoload the payload from `/data/nexHEN/payloads`
- Or the latest **GoldHEN** (**v2.4b18.8**) with ELF support
- Or **John Törnblom's `elfldr`**
  - ⚠️ May be unstable on older firmware (≤ 9.00)

### 🎮 PlayStation 5
- Use **nexHEN**'s payload autoload, or send the payload to an `elfldr` socket (port 9021)
- Or use **etaHEN**'s built-in payload loader (Toolbox)

The .NET library can also send the payload for you: `await api.SendPayload("192.168.1.50");`

### Quick check

```sh
curl http://192.168.1.50:2567/version
```

### Console Manager

A Windows app in [`source/ConsoleManager`](source/ConsoleManager) (.NET 10). It finds consoles on the network, keeps the ones you save, and has a page for each area: overview and controls, applications, payloads and packages, files, processes and plugins, memory with scans and frozen values, cheats, debugger, kernel, system and logs.

```sh
dotnet run --project source/ConsoleManager -c Release
```

### From C#

```csharp
var api = new Library();
await api.Connect("192.168.1.50");

await api.GetProcessList();
foreach (var p in api.ProcessList)
    Console.WriteLine($"{p.PID} {p.Exec}");

await api.Disconnect();
```

Tools written for ps4debug, ps5debug or Frame4 [connect to NexusFramework directly](docs/ps4debug.md). There are also [drop-in `libdebug.dll` and `libframe4.dll`](source/libraries/.NET/compat) for their DLLs.

See the [C# guide](docs/csharp.md) and the runnable examples in [`source/libraries/.NET/Examples`](source/libraries/.NET/Examples) (`dotnet run -- <console-ip> <example>`).

---

## 📚 Documentation

- [C# library guide](docs/csharp.md): concepts, process targets, error handling, and snippets for every area
- [Errors](docs/errors.md): the error format, every error code, and how clients should react
- [ps4debug, ps5debug and Frame4 tools](docs/ps4debug.md): ports, how to turn it off, and what differs
- HTTP API reference:
  - [Connection and session](docs/api/connection.md)
  - [System](docs/api/system.md)
  - [Files](docs/api/files.md)
  - [Payloads and packages](docs/api/install.md)
  - [Processes](docs/api/processes.md) (including how a target process is chosen)
  - [Memory](docs/api/memory.md)
  - [Kernel](docs/api/kernel.md)
  - [Injection and remote calls](docs/api/injection.md)
  - [Hooks](docs/api/hooks.md)
  - [Scanning](docs/api/scanning.md)
  - [Debugger](docs/api/debugger.md)

### Safety

Commands that need a process act on the running game. With no game open they refuse rather than touching the home screen (`SceShellUI`), which is only used when named explicitly. Writing memory, injecting code, hooking and debugging can crash the target: test on games, not system processes.

---

## 🔨 Building

The payload builds with [ps-payload-sdk](https://github.com/ps-payload-dev/sdk-nxg) for both consoles:

```sh
git clone --recursive https://github.com/ItsJokerZz/NexusFramework.git && cd NexusFramework
export PS4_PAYLOAD_SDK=/opt/ps-payload-sdk/ps4 PS5_PAYLOAD_SDK=/opt/ps-payload-sdk/ps5
cd source && ./build.sh
```

The payload's libraries are git submodules in `source/console/deps`; a clone made without `--recursive` fetches them on the first build.

| Library | For | License |
|---|---|---|
| [NineS](https://github.com/ps-payload-dev/NineS), [elfldr](https://github.com/ps-payload-dev/elfldr-nxg), [lib-ptrace](https://github.com/ps-payload-dev/lib-ptrace) | Injection and process control | see each repository |
| [JSON for Modern C++](https://github.com/nlohmann/json) | JSON | MIT |
| [Zydis](https://github.com/zyantific/zydis) and Zycore | Disassembler | MIT |
| [AsmJit](https://github.com/asmjit/asmjit) and [AsmTK](https://github.com/asmjit/asmtk) | Assembler | Zlib |

`git submodule update --remote` moves the libraries that follow a branch to their latest commits. AsmJit stays at a fixed commit, the last one the current AsmTK builds with; move the two together.

The outputs land in `source/console/output/` and are copied into the .NET library's `payloads/` folder. `dotnet build source/libraries/.NET/NexusFramework.slnx -c Release` builds the library and the drop-in `libdebug.dll` and `libframe4.dll`, all three into `source/libraries/.NET/bin/Release/netstandard2.0/`. `dotnet build source/ConsoleManager -c Release` builds the Console Manager on Windows.

---

*Contributions and feedback are welcome during this early build phase.*

---

## License
This project is licensed under the GNU General Public License v3.0 - see the [LICENSE](LICENSE) file for details.

---
