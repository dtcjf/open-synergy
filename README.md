<p align="center">
  <img src="packaging/assets/OpenSynergy-logo.png" width="128" height="128" alt="OpenSynergy Logo">
</p>

# OpenSynergy

[English](README.md) | [简体中文](README.zh-CN.md)

[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)

OpenSynergy is a lightweight, open-source keyboard and mouse sharing tool (software KVM) for local networks. Connect a physical keyboard and mouse to one host computer and control multiple macOS and Windows computers with it: move the pointer to a shared screen edge and focus switches to the adjacent computer.

It is an independent, from-scratch C++17 implementation of a Synergy-style core feature set, with zero third-party dependencies. Current version: **0.1.0**.

## Contents

- [Features](#features)
- [Supported platforms](#supported-platforms)
- [Building from source](#building-from-source)
- [Installation](#installation)
- [Usage](#usage)
- [Configuration file](#configuration-file)
- [Architecture](#architecture)
- [Testing](#testing)
- [Known limitations](#known-limitations)
- [Security notes](#security-notes)
- [Roadmap](#roadmap)
- [Disclaimer](#disclaimer)
- [License](#license)

## Features

- **Keyboard, mouse & extended input sharing** — forwards mouse movement, left/right/middle + **Mouse 4/5 (Back/Forward)** buttons, dragging, **high-res smooth scrolling (with fixed macOS ↔ Windows horizontal scroll polarity)**, full keyboard, **F13–F24, Menu key, and Media keys (Volume/Mute/Play-Pause/Next/Prev)**.
- **Cross-platform ergonomics & hotkeys** — per-client **Ctrl ↔ Cmd swap** (for seamless macOS ↔ Windows copy/paste), vertical/horizontal scroll inversion, and cursor speed scaling; **Dead Corners**, **Edge Switch Delay**, **Require Alt/Ctrl**, and **Double-Tap Edge** anti-accident switching; global hotkeys (`ScrollLock` cursor lock, `Ctrl+Alt+Esc` emergency return to host, `Ctrl+Alt+1..9` / arrow keys quick switch).
- **Zero-dependency End-to-End Encryption & LAN Auto-Discovery** — built-in **Noise_XX (X25519 + ChaCha20-Poly1305 + SHA-256)** encryption with persistent device fingerprints, optional **6-digit PIN pairing / TOFU trusted peers**, and **one-click host approval banner** for incoming clients; **UDP LAN auto-discovery** with automatic DHCP IP following.
- **Zero-RAM-amplification streaming clipboard & cross-machine Drag-and-Drop** — text, images (coexisting with text), and files/folders stream directly between disk and socket (~2 MB memory footprint even on 32-bit Windows 7); per-type filters, live transfer progress/cancel, optional **Lazy (metadata-first)** pull mode, and **cross-machine file drag-and-drop**.
- **Multi-monitor & visual polish** — full multi-monitor virtual desktop support on macOS, Windows (`MOUSEEVENTF_VIRTUALDESK`), and Linux (XRandR) with hot resolution/monitor sync, Wake-on-Enter, visual switch-cue ring, and crash-safe Windows host cursor hiding.
- **Menu bar / system tray, autostart & bilingual UI** — macOS Menu Bar & Windows System Tray with close-to-tray, launch at login, auto-start sharing, `zh-CN` / `en-US` language switching, timestamped log levels and log export.
- **Windows lock-screen & UAC support** — optional `LocalSystem` service keeps Windows controllable on lock screens, login screens, and UAC prompts (install/start/stop/uninstall from GUI or CLI).
- **Cross-platform targets** — macOS (`arm64` & Universal `arm64+x86_64`), Windows 7 SP1 x86, Windows 10/11 x64, and Linux (X11/XTest/XRandR/XFixes CLI).

## Supported platforms

| Platform | Architecture | Notes |
| --- | --- | --- |
| macOS 11+ | arm64 / Universal (`arm64+x86_64`) | Native `.app` with Menu Bar icon & `.icns`; `CGEventTap` capture, `CGEvent` injection, multi-monitor; requires Accessibility permission |
| Windows 7 SP1 | 32-bit (x86) | Low-level hooks (`WH_KEYBOARD_LL` / `WH_MOUSE_LL`), `SendInput` (`MOUSEEVENTF_VIRTUALDESK` multi-monitor); static CRT, ComCtl32 v6 manifest & tray |
| Windows 10 / 11 | 64-bit (x64) | Same code base; UCRT ships with the OS |
| Linux | x86_64 / arm64 | X11 (`XTest` / `XRandR` / `XFixes`) CLI backend (gracefully falls back to `null` test backend when X11 dev headers are absent) |

Both macOS and Windows support both roles (host and client).

## Building from source

Requirements: CMake 3.20+, a C++17 compiler and the platform SDK. Only macOS (Apple Silicon) and Windows (x86/x64) are supported targets.

CMake options:

| Option | Default | Description |
| --- | --- | --- |
| `OPEN_SYNC_BUILD_GUI` | `ON` | Build the native GUI application |
| `OPEN_SYNC_BUILD_TESTS` | `ON` | Build the `synergy-tests` test executable |

### macOS (Apple Silicon)

Requires Xcode Command Line Tools (`xcode-select --install`).

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/synergy-tests        # unit + loopback integration tests
open build/OpenSynergy.app
```

Build outputs: `build/OpenSynergy.app` (GUI), `build/open-synergy-cli` (CLI) and `build/synergy-tests`.

To build the release bundle and zip:

```sh
scripts/package-macos.sh
```

The script builds, runs the tests, ad-hoc signs `build/OpenSynergy.app`, and writes `dist/OpenSynergy.app` and `dist/OpenSynergy-macOS-arm64.zip`.

### Windows 7 SP1 x86 (native MSVC build)

Requires **Visual Studio 2019 (v142)** with the "Desktop development with C++" workload, and CMake 3.20+. VS2022 dropped Windows 7 targets and must not be used for this build. From PowerShell:

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-windows.ps1
```

The script configures `-A Win32` with the static CRT (`/MT`), builds into `build-win/` and runs the tests (`ctest`). The x86 executables (`OpenSynergy.exe`, `open-synergy-cli.exe`) are built into `build-win/` with the static CRT, so they run on a clean Windows 7 SP1 machine without the VC++ redistributable. Always verify the produced binaries on a real Windows 7 SP1 machine before release.

### Cross-compiling Windows packages (MinGW-w64 + NSIS)

Windows installers and portable zips can be cross-built on Linux (Debian/Ubuntu or GitHub Codespaces) or macOS with MinGW-w64 and NSIS. This is the recommended way to produce release packages.

Prerequisites (Debian/Ubuntu):

```sh
sudo apt-get install -y \
  g++-mingw-w64-i686 g++-mingw-w64-i686-posix binutils-mingw-w64-i686 \
  g++-mingw-w64-x86-64 g++-mingw-w64-x86-64-posix binutils-mingw-w64-x86-64 \
  cmake nsis zip file
```

On macOS: `brew install mingw-w64 cmake nsis zip`. On Debian/Ubuntu the build scripts install missing packages automatically via `apt-get`.

**GitHub Codespaces:** the repository includes `.devcontainer/`, which preinstalls the i686/x86_64 MinGW-w64 (posix thread model) toolchains and NSIS. Open a Codespace for this repository (or `gh codespace create -R dtcjf/open-synergy -b main`) and run from the repository root:

```sh
./scripts/build-windows-cross.sh       # Windows 7 SP1 x86
./scripts/build-windows-cross-x64.sh   # Windows 10/11 x64
```

What the scripts do:

- **`build-windows-cross.sh` (Win7 x86)** configures with `cmake/mingw-i686-win7.cmake` (`_WIN32_WINNT=0x0601`, subsystem version 6.1, static `libgcc`/`libstdc++`/`libwinpthread`, system `msvcrt.dll` CRT). Before packaging it audits the PE headers: x86 machine, subsystem 6.1, and no `api-ms-win-*` / VC++ / libstdc++ / libwinpthread imports. Outputs:
  - `dist/OpenSynergy-0.0.1-win7-x86-setup.exe` — NSIS installer (admin install, Start Menu shortcuts, uninstall entry)
  - `dist/OpenSynergy-0.0.1-win32-portable.zip` — portable build
- **`build-windows-cross-x64.sh` (Win10/11 x64)** configures with `cmake/mingw-x86_64-win10.cmake`, static `libgcc`/`libstdc++`/`libwinpthread`, subsystem version 6.1. PE audit: x86_64, subsystem 6.1, no `VCRUNTIME` / `MSVCP` / libstdc++ / libwinpthread imports (UCRT `api-ms-win-crt-*` imports are allowed; Windows 10/11 ship them). Outputs:
  - `dist/OpenSynergy-0.0.1-win10-x64-setup.exe` — NSIS installer (installs to `Program Files\OpenSynergy`, 64-bit registry view; silently removes an old 32-bit Win7 install first)
  - `dist/OpenSynergy-0.0.1-win64-portable.zip` — portable build
- Both scripts accept `VERSION=<version>` (default `0.0.1`) and `SKIP_PACKAGE=1` (skip NSIS/zip) and print SHA-256 checksums of the packages.

Manual cross-configure if you prefer not to use the wrapper scripts:

```sh
cmake -S . -B build-win-cross -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-i686-win7.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build-win-cross -j
cmake -S . -B build-win-cross-x64 -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-x86_64-win10.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build-win-cross-x64 -j
```

The PE audits are not runtime tests — verify both packages on real Windows 7 SP1 x86 and Windows 10/11 x64 machines before releasing.

## Installation

### macOS

1. Unzip `OpenSynergy-macOS-arm64.zip` (produced by `scripts/package-macos.sh`) and move `OpenSynergy.app` to `/Applications`.
2. The bundle is ad-hoc signed and not notarized. If Gatekeeper blocks the first launch, right-click the app and choose **Open**, or allow it under **System Settings → Privacy & Security**.
3. Grant the Accessibility permission (see [Quick start](#quick-start-gui)).

### Windows

- **Installer:** run `OpenSynergy-<version>-win7-x86-setup.exe` (Windows 7) or `OpenSynergy-<version>-win10-x64-setup.exe` (Windows 10/11) as administrator. It installs to `Program Files`, adds Start Menu shortcuts and an entry in Apps & Features. The x64 installer first removes an existing 32-bit Win7 installation. Uninstalling stops and removes the lock-screen service.
- **Portable:** unzip `OpenSynergy-<version>-win32-portable.zip` or `OpenSynergy-<version>-win64-portable.zip` and run `OpenSynergy.exe` (the CLI `open-synergy-cli.exe` is included in the same folder).

## Usage

### Quick start (GUI)

The GUI is currently in Chinese; menu names below are given in Chinese with an English explanation.

Before the first run:

- **macOS (both host and client):** OpenSynergy needs the Accessibility permission for both capturing and injecting input. Open **System Settings → Privacy & Security → Accessibility**, enable **OpenSynergy**, then quit and relaunch the app. The main window shows a permission banner with **请求授权** and **打开系统设置** buttons; the same actions are in the **服务** menu. After rebuilding or overwriting the `.app`, remove it from the Accessibility list and add it again.
- **Windows:** allow OpenSynergy through Windows Firewall (the host must accept inbound TCP port 24800; clients must be able to reach the host IP). If the capture hook fails to start, or you need to control elevated/administrator windows, run OpenSynergy as administrator.

Configure the host:

1. Start OpenSynergy on both computers. The main window shows **本机局域网 IP** (local LAN IP); the **复制 IP** button copies it.
2. On the host: **连接配置 → 服务端配置 (主机模式)...** — set role **主机 (Server)**, **本机名称** (e.g. `MacPC`), port `24800` (default) and click **保存配置**.
3. On the host: **主机管理 → 控制机器列表...** — enter the client's name (it must exactly match the client's **本机名称**, case-sensitive) and click **添加/更新**.
4. On the host: **主机管理 → 屏幕布局...** — drag the client's screen block next to the host screen (blocks snap on release and never overlap), or select the client and use the **放主机左/右/上/下** quick-placement buttons. A bright-green thick edge marks a crossable edge. Changes apply immediately while sharing is running; the host block is marked `★`.
5. On the host: click **启动共享** on the main window (or **服务 → 启动共享**).

Configure the client:

6. On the client: **连接配置 → 客户端配置 (被控机模式)...** — set role **被控机 (Client)**, **本机名称** identical to the name added on the host, **主机 IP** = the host's LAN IP and the same port; click **保存配置**, then **启动共享**. The client dials the host and reconnects automatically if the connection drops; its real screen resolution is reported on handshake and the host layout is resized to match.

Using it:

7. Move the host pointer against a bright-green edge to enter the client; move it back through the corresponding edge to return. While a client is controlled, the host pointer is parked at the center of the host's primary screen and hidden.

### Clipboard sync

Enable **同步剪贴板（文字/图片/文件）** (menu **连接配置 → 同步剪贴板（文字/图片/文件）**, or `clipboard=1` in the config file) on **both** ends. It is on by default.

- When the pointer enters a client, the host clipboard is synced to that client; while the client has focus, new content copied on the host is pushed immediately.
- When switching back to the host (or to another client), content copied on the client is synced to the host and forwarded to the currently controlled client.
- Supported formats: plain text (newlines converted automatically), images (PNG is exchanged; Windows writes `CF_DIB` + PNG), and files/folders copied in Finder or Explorer. Received files are first written to the system temp directory under `OpenSynergy-Clipboard/` (only the two most recent transfers are kept), then placed on the clipboard as files — paste directly.
- The per-sync size limit defaults to 100 MB (`clipboardMaxMB`, maximum 1024). Oversized content is not synced and a message is written to the log. Transfers use low-priority chunks so they do not affect keyboard/mouse latency.
- macOS may ask for file-access permission when reading files from Desktop, Documents or Downloads; allow it.

### Windows lock screen / UAC support (background service)

Windows isolates the lock screen, the login screen and UAC prompts in the `WinSta0\Winlogon` secure desktop, where a normal process (even an administrator) cannot inject input. To keep controlling a Windows machine at the lock screen:

1. Open OpenSynergy on Windows, configure role, name, port and host IP, and click **保存配置**.
2. Choose **服务 → 启用锁屏后台服务** and accept the UAC prompt (the configuration window also has a service button).
   - The installed Windows service is named `OpenSynergy` (`LocalSystem`, starts automatically at boot).
   - The service runs in Session 0 and launches `open-synergy-cli.exe --service-worker` as `SYSTEM` in the active interactive console session (`WTSGetActiveConsoleSessionId`).
   - Input capture and injection threads follow the desktop switch between `Default` and `Winlogon` via `OpenInputDesktop` + `SetThreadDesktop`. Clipboard sync is skipped on the lock-screen desktop to avoid leaking clipboard content.
   - The configuration file is copied to `%ProgramData%\OpenSynergy\open-synergy.conf` (so it works with non-ASCII usernames and before anyone logs in); service logs are written to `%ProgramData%\OpenSynergy\service.log`.
3. After changing the configuration, stop and restart the service (**服务 → 停止锁屏后台服务**, then **启动锁屏后台服务**) so the new settings take effect.
4. The same operations are available from an elevated command prompt:

   ```cmd
   open-synergy-cli.exe --install-service --config C:\path\to\.open-synergy.conf
   open-synergy-cli.exe --stop-service
   open-synergy-cli.exe --start-service
   open-synergy-cli.exe --uninstall-service
   open-synergy-cli.exe --restart-service
   ```

5. Uninstalling OpenSynergy stops and removes the service automatically.

`Ctrl+Alt+Del` remains restricted by Windows security policy.

### CLI

`open-synergy-cli` is the headless executable (built as `build/open-synergy-cli` on macOS, `open-synergy-cli.exe` on Windows). It is useful for scripting, debugging and permission-free testing.

```sh
# Host in demo mode (null backend + synthetic events, no input permissions needed)
open-synergy-cli --backend null --role server --name HostPC --port 24931 \
  --client 'ClientA=1920,0,1920,1080@127.0.0.1' --demo

# Client
open-synergy-cli --backend null --role client --name ClientA \
  --server-host 127.0.0.1 --port 24931
```

| Option | Description |
| --- | --- |
| `--config <path>` | Config file (default: `open-synergy.conf` in the current directory; created if missing) |
| `--role server\|client` | Override the configured role |
| `--name <name>` | This machine's screen name |
| `--port <n>` | Listen port (server) / server port (client) |
| `--server-host <ip>` | Host address (client role) |
| `--listen-host <ip>` | Listen address (server role; default `0.0.0.0`) |
| `--backend real\|null` | Input backend (`null` = no real capture/injection, for testing) |
| `--no-clipboard` | Disable clipboard sync (text / images / files) |
| `--client <name>=<x>,<y>,<w>,<h>@<ip>[:<port>]` | Add or update a client screen in the layout |
| `--demo` | Synthesize mouse/keyboard events (null-backend integration demo) |
| `--install-service` / `--uninstall-service` / `--start-service` / `--stop-service` / `--restart-service` | Windows only: manage the lock-screen background service (elevated) |
| `--help` | Show all options |

`--backend real` is the default and uses real capture/injection. Note that the GUI always saves to `~/.open-synergy.conf`, while the CLI defaults to `./open-synergy.conf`; pass `--config ~/.open-synergy.conf` to reuse the GUI configuration.

## Configuration file

The GUI and CLI share the same INI-style format. The GUI stores it at `~/.open-synergy.conf` (`%USERPROFILE%\.open-synergy.conf` on Windows); the CLI uses the path given to `--config`.

```ini
[app]
role=server
name=MyMac
listen=0.0.0.0
port=24800
serverHost=192.168.1.20
serverPort=24800
backend=real
clipboard=1
clipboardMaxMB=100

[screen "MyMac"]
x=0
y=0
w=1920
h=1080
ip=
port=24800
host=1

[screen "WinPC"]
x=1920
y=0
w=1920
h=1080
ip=192.168.1.20
port=24800
host=0
```

| Key | Meaning |
| --- | --- |
| `role` | `server` (host) or `client` (controlled machine) |
| `name` | Local screen name; case-sensitive, must match the name in the host's machine list |
| `listen` | Listen address for the host (default `0.0.0.0`) |
| `port` | Host listen port / default screen port (default `24800`) |
| `serverHost`, `serverPort` | Host address and port used by a client |
| `backend` | `real` (default) or `null` (virtual test backend) |
| `clipboard` | `1` enables clipboard sync (default), `0` disables it |
| `clipboardMaxMB` | Per-transfer clipboard size limit in MB (default `100`, max `1024`) |
| `[screen "<name>"]` | One screen rectangle: `x`, `y`, `w`, `h` (pixel rectangle in the virtual desktop), `ip` (informational note), `port`, and `host=1` for the single host screen or `host=0` for clients |

## Architecture

```
src/core/       Protocol codec (12-byte frame header) / TCP networking / layout geometry /
                config / engine / HID key map / clipboard model and sync
src/platform/   Platform abstraction interfaces: IScreenInfo / IInputInjector / IInputCapture / IClipboard
  macos/        CGEventTap capture, CGEvent injection, permission checks, NSPasteboard
  windows/      WH_KEYBOARD_LL / WH_MOUSE_LL hooks, SendInput, clipboard, Windows service
src/app/        CLI, macOS AppKit GUI, Windows Win32 GUI, Info.plist
tests/          Protocol/layout/key-map/config unit tests + two-engine loopback integration tests
cmake/          MinGW-w64 cross toolchain files (Win7 i686, Win10/11 x86_64)
scripts/        Build and packaging scripts
packaging/      NSIS installer script
.devcontainer/  Codespaces environment for the Windows cross-build
```

- The wire protocol uses USB HID usage codes as the canonical key codes (macOS virtual key codes and Windows scan codes are not compatible), so each side maintains its own mapping table (`src/core/KeyMap.cpp`).
- The mouse uses absolute coordinates in the client screen's pixel space, independent of pointer acceleration settings on either machine.
- The engine (`src/core/Engine.cpp`) is the single owner of the switching state machine: the host computes virtual-desktop coordinates from its primary screen origin; after entering a client it parks the local pointer at the screen center and advances the client's virtual coordinates using pointer deltas; leaving the layout switches back. The client is a stateless injection endpoint.

## Testing

```sh
cmake --build build && ./build/synergy-tests   # macOS
ctest --test-dir build                         # same tests via CTest
```

For the MSVC build: `ctest --test-dir build-win -C Release --output-on-failure`. Cross-build outputs include `build-win-cross/synergy-tests.exe` and `build-win-cross-x64/synergy-tests.exe`.

Coverage includes: frame encoding/decoding (fragmented feeds and bad data), layout adjacency and out-of-bounds checks, HID mapping on both platforms, config round-trip, two-engine server/client loopback (switching, key forwarding, release on return), clipboard serialization / chunk reassembly / path sanitization / file staging, and two-engine clipboard sync (push on entering a client, upload on return, no echo loops).

## Known limitations

- On the host, switching triggers as soon as the pointer touches the edge pixel (the OS clamps the pointer inside the screen, so "moving further out" cannot be detected).
- Non-US keyboard layouts, dead keys and IME composition are not supported (keys are transferred as HID usage codes + scan codes).
- **Windows:** in normal foreground mode, injection is rejected by the system on the UAC secure desktop, the lock/login screen and higher-integrity processes (UIPI). Installing the `LocalSystem` lock-screen service (see above) enables control at the lock screen, login screen and UAC prompts; `Ctrl+Alt+Del` remains restricted. If the capture hook fails or you need to control elevated windows, run as administrator.
- **macOS:** the lock screen / login window cannot be controlled.
- Clipboard content larger than the configured limit is not synced.
- Multi-monitor hosts are not supported yet.

## Security notes

Starting in **0.1.0**, OpenSynergy enables **zero-dependency End-to-End Encryption (Noise_XX: X25519 key exchange + ChaCha20-Poly1305 AEAD + SHA-256 persistent fingerprints)** by default for all keyboard, mouse, clipboard, and drag-and-drop traffic. Enable Pairing Mode (`requirePairing=1` / `--require-pairing`) on shared networks to require a 6-digit PIN or explicit TOFU fingerprint approval. For debugging, plaintext mode can still be opted into via `encryption=0` or `--no-encryption`.

## Roadmap

Shipped in **0.1.0**: Noise_XX E2E encryption & PIN pairing, UDP LAN auto-discovery & one-click host approval, multi-monitor support & hot geometry sync, per-client Ctrl↔Cmd swap / scroll inversion / mouse speed, dead corners & edge switch delay, global hotkeys, Menu Bar / System Tray & launch at login, zero-RAM streaming clipboard & lazy pull, cross-machine file drag-and-drop, Linux X11 CLI backend, bilingual zh/en UI, and GitHub Actions CI.

Future exploration: native Wayland (`libei` / XDG RemoteDesktop Portal), native Linux GUI, and OS-level delayed clipboard rendering (`WM_RENDERFORMAT` / `NSPasteboardItemDataProvider`).

## Disclaimer

OpenSynergy is an independent open-source project. It is not affiliated with, endorsed by, or connected to Symless Ltd or the Synergy project; "Synergy" is a trademark of Symless Ltd. OpenSynergy is a from-scratch implementation inspired by the same use case, uses its own wire protocol, and cannot interoperate with Synergy, Barrier or Deskflow.

## License

OpenSynergy is licensed under the **GNU General Public License v3.0 (GPL-3.0)**. See [LICENSE](LICENSE) for the full license text.

Copyright (C) 2026 dtcjf.
