<p align="center">
  <img src="packaging/assets/OpenSynergy-logo.png" width="128" height="128" alt="OpenSynergy Logo">
</p>

# OpenSynergy

[English](README.md) | [简体中文](README.zh-CN.md)

[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)

OpenSynergy is a lightweight, open-source keyboard and mouse sharing tool (software KVM) for local networks. Connect a physical keyboard and mouse to one host computer and control multiple macOS, Windows, and Linux computers with it: move the pointer to a shared screen edge and focus switches to the adjacent computer.

It is an independent, from-scratch C++17 implementation of a Synergy-style core feature set, with zero third-party dependencies. Current version: **0.0.6**.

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

- **Keyboard, mouse & extended input sharing** — forwards mouse movement, left/right/middle + **Mouse 4/5 (Back/Forward)** buttons, dragging, **high-res smooth scrolling (with aligned macOS ↔ Windows horizontal scroll polarity)**, full keyboard, **F13–F24, Menu key, Media keys (Volume/Mute/Play-Pause/Next/Prev)**, and **Unicode codepoint fallback**.
- **Cross-platform ergonomics & hotkeys** — per-client **Ctrl ↔ Cmd swap** (for seamless macOS ↔ Windows copy/paste), vertical/horizontal scroll inversion, and cursor speed scaling (`0.25x`–`4.0x`); **Dead Corners**, **Edge Switch Delay**, **Require Alt/Ctrl**, and **Double-Tap Edge** anti-accident switching; global host hotkeys (`Ctrl+Alt+Esc` emergency return to host, `Ctrl+Alt+1..9` / arrow keys quick switch).
- **Zero-dependency End-to-End Encryption & Multi-NIC LAN Auto-Discovery** — built-in **OSE2 (Noise_XX + CPace-X25519 PAKE + ChaCha20-Poly1305 + SHA-256/HKDF)** encryption with persistent 256-bit TOFU server key pinning, optional **6-digit PIN pairing / trusted peers** (with per-IP brute-force rate limiting), and **one-click host approval banner** for incoming clients; **multi-NIC UDP LAN auto-discovery** with dedicated per-interface bound broadcast sockets (`IP_BOUND_IF` / `IP_UNICAST_IF` / `SO_BINDTODEVICE`), same-subnet reply affinity, and automatic multi-NIC / DHCP failover.
- **First-class Multi-NIC Compatibility** — structured cross-platform adapter discovery & priority ranking (wired Ethernet > Wi-Fi > Thunderbolt/OS bridge > direct link-local `169.254/16` > VPN > virtual, with fake-IP proxy TUN filtered out by default) across macOS (`SystemConfiguration`), Windows 7 SP1+ (`GetAdaptersAddresses` gateway + metric), and Linux (`sysfs` + `/proc/net/route`); Happy-Eyeballs parallel multi-address TCP connect (`connectToAny`) supporting comma-separated fallback Host IPs; strict per-NIC inbound/outbound binding (`networkInterface` / `--interface`, including VPN, virtual, and direct-cable adapters on demand); and an Overview NIC/IP picker with per-adapter copy and hot-plug auto-refresh.
- **Zero-RAM-amplification streaming clipboard & cross-machine Drag-and-Drop** — text, images (coexisting with text), and files/folders stream directly between disk and socket (~2 MB peak memory even on 32-bit Windows 7); per-type filters, live transfer progress/cancel, optional **Lazy (metadata-first)** pull mode, and **cross-machine file drag-and-drop**.
- **Multi-monitor & visual polish** — full multi-monitor virtual desktop support on macOS, Windows (`MOUSEEVENTF_VIRTUALDESK`), and Linux (XRandR) with hot resolution/monitor sync, Wake-on-Enter, visual switch-cue overlay, and crash-safe Windows host cursor hiding.
- **Unified cross-platform desktop UI, tray & bilingual support** — single-window utility workspace shared across macOS (AppKit, native Light/Dark mode & SF Symbols) and Windows (modern flat Win32 cards, custom sidebar & segmented tabs) with left sidebar navigation (**Overview**, **Screens & Devices**, **Settings**, **Logs**, **Help & Guide**), persistent top action bar (**Save Config** + unsaved indicator + **Start/Stop Sharing**), unified **Service / View / Tools / Help** menus & keyboard shortcuts (`Cmd/Ctrl+1..5`, `Cmd/Ctrl+R`, `Cmd/Ctrl+S`), Menu Bar / System Tray with close-to-tray, launch at login, auto-start sharing, live `zh-CN` / `en-US` language switching, and timestamped leveled log export.
- **Windows lock-screen & UAC support** — default-on hardened `LocalSystem` background service (`windowsService=1`, with `TokenUIAccess=1`, live GUI status & log streaming, and foreground fallback on UAC cancel) keeps Windows controllable on lock screens (`Win+L`), login screens, and UAC prompts, isolating its binary and identity key under ACL-locked `%ProgramData%\OpenSynergy\` and staging received clipboard/drag files into the active console user's private `%LOCALAPPDATA%\Temp`.
- **Cross-platform targets** — macOS (`arm64` & Universal `arm64+x86_64`), Windows 7 SP1 x86, Windows 10/11 x64, and Linux (X11/XTest/XRandR/XFixes CLI).

## Supported platforms

| Platform | Architecture | Notes |
| --- | --- | --- |
| macOS 11+ | arm64 / Universal (`arm64+x86_64`) | Native `.app` with Menu Bar icon & `.icns`; `CGEventTap` capture, `CGEvent` injection, multi-monitor; requires Accessibility permission |
| Windows 7 SP1 | 32-bit (x86) | Low-level hooks (`WH_KEYBOARD_LL` / `WH_MOUSE_LL`), `SendInput` (`MOUSEEVENTF_VIRTUALDESK` multi-monitor); static CRT, ComCtl32 v6 manifest & system tray |
| Windows 10 / 11 | 64-bit (x64) | Same code base; UCRT ships with the OS |
| Linux | x86_64 / arm64 | X11 (`XTest` / `XRandR` / `XFixes`) CLI backend with event-driven `XFixes` clipboard monitoring (uses `xclip` with full `TARGETS` support for text/PNG/BMP/files; falls back to `null` test backend when X11 dev headers are absent) |

macOS, Windows, and Linux (X11 CLI) all support both roles (host and client).

## Building from source

Requirements: CMake 3.20+, a C++17 compiler, and the target platform SDK.

CMake options:

| Option | Default | Description |
| --- | --- | --- |
| `OPEN_SYNC_BUILD_GUI` | `ON` | Build the native GUI application (macOS AppKit / Windows Win32) |
| `OPEN_SYNC_BUILD_TESTS` | `ON` | Build the `synergy-tests` unit & integration test executable |
| `OPEN_SYNC_MACOS_UNIVERSAL` | `OFF` | Build a macOS Universal Binary (`arm64` + `x86_64`) |

### macOS (Apple Silicon / Universal)

Requires Xcode Command Line Tools (`xcode-select --install`).

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/synergy-tests        # unit + crypto + loopback integration tests
open build/OpenSynergy.app
```

To build a Universal Binary (`arm64` + `x86_64`), pass `-DOPEN_SYNC_MACOS_UNIVERSAL=ON`.

Build outputs: `build/OpenSynergy.app` (GUI), `build/open-synergy-cli` (CLI), and `build/synergy-tests`.

To build, test, ad-hoc sign, and archive the release bundle:

```sh
./scripts/package-macos.sh              # dist/OpenSynergy-0.0.6-macOS-<arch>.zip
UNIVERSAL=1 ./scripts/package-macos.sh  # dist/OpenSynergy-0.0.6-macOS-universal.zip
```

Both modes also copy the signed bundle to `dist/OpenSynergy.app` and accept `VERSION=<version>` (default `0.0.6`).

### Linux (X11 CLI)

Requires CMake, g++ (or clang++), and X11 development libraries (`xclip` is recommended at runtime for clipboard sync):

```sh
sudo apt-get install -y cmake g++ libx11-dev libxtst-dev libxrandr-dev libxfixes-dev xclip
cmake -S . -B build-linux -DCMAKE_BUILD_TYPE=Release
cmake --build build-linux -j
ctest --test-dir build-linux --output-on-failure
```

Build outputs: `build-linux/open-synergy-cli` and `build-linux/synergy-tests`. If X11 dev headers are not installed, CMake falls back gracefully to the headless `null` test backend.

### Windows 7 SP1 x86 (native MSVC build)

Requires **Visual Studio 2019 (v142)** with the "Desktop development with C++" workload, and CMake 3.20+. VS2022 dropped Windows 7 targets and must not be used for this build. From PowerShell:

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-windows.ps1
```

The script configures `-A Win32` with the static CRT (`/MT`), builds into `build-win/` and runs the tests (`ctest`). The x86 executables (`OpenSynergy.exe`, `open-synergy-cli.exe`) are built into `build-win/` with the static CRT, so they run on a clean Windows 7 SP1 machine without the VC++ redistributable. Always verify the produced binaries on a real Windows 7 SP1 machine before release.

### Cross-compiling Windows packages (MinGW-w64 + NSIS)

Windows installers and portable zips can be cross-built on Linux (Debian/Ubuntu, GitHub Actions, or GitHub Codespaces) or macOS with MinGW-w64 and NSIS. This is the recommended way to produce release packages.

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

- **`build-windows-cross.sh` (Win7 x86)** configures with `cmake/mingw-i686-win7.cmake` (`_WIN32_WINNT=0x0601`, subsystem version 6.1, static `libgcc`/`libstdc++`/`libwinpthread`, system `msvcrt.dll` CRT). Before packaging it audits the PE headers: x86 machine, subsystem 6.1, and no `api-ms-win-*` / VC++ / libstdc++ / libwinpthread imports. (Note: macOS Homebrew `mingw-w64` links UCRT; build official Win7 SP1 packages on Debian/Ubuntu CI or Visual Studio 2019.) Outputs:
  - `dist/OpenSynergy-0.0.6-win7-x86-setup.exe` — NSIS MUI2 installer (admin install, Start Menu & optional Desktop shortcuts, optional Windows Firewall rules for TCP 24800 / UDP 24801, uninstall entry)
  - `dist/OpenSynergy-0.0.6-win32-portable.zip` — portable build
- **`build-windows-cross-x64.sh` (Win10/11 x64)** configures with `cmake/mingw-x86_64-win10.cmake`, static `libgcc`/`libstdc++`/`libwinpthread`, subsystem version 6.1. PE audit: x86_64, subsystem 6.1, no `VCRUNTIME` / `MSVCP` / libstdc++ / libwinpthread imports (UCRT `api-ms-win-crt-*` imports are allowed; Windows 10/11 ship them). Outputs:
  - `dist/OpenSynergy-0.0.6-win10-x64-setup.exe` — NSIS MUI2 installer (installs to `Program Files\OpenSynergy`, 64-bit registry view; silently removes an old 32-bit Win7 install first)
  - `dist/OpenSynergy-0.0.6-win64-portable.zip` — portable build
- Both scripts accept `VERSION=<version>` (default `0.0.6`) and `SKIP_PACKAGE=1` (skip NSIS/zip) and print SHA-256 checksums of the packages.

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

1. Unzip `OpenSynergy-<version>-macOS-universal.zip` (works on both Apple Silicon and Intel Macs) or `OpenSynergy-<version>-macOS-arm64.zip` and move `OpenSynergy.app` to `/Applications`.
2. The bundle is ad-hoc signed and not notarized. If Gatekeeper blocks the first launch, right-click the app and choose **Open**, or allow it under **System Settings → Privacy & Security**.
3. Grant the Accessibility permission (see [Quick start](#quick-start-gui)).

### Windows

- **Installer:** run `OpenSynergy-<version>-win7-x86-setup.exe` (Windows 7) or `OpenSynergy-<version>-win10-x64-setup.exe` (Windows 10/11) as administrator. The Modern UI 2 installer installs to `Program Files`, creates Start Menu shortcuts (plus an optional Desktop shortcut), can add Windows Firewall rules for TCP 24800 & UDP 24801, and registers an entry in Apps & Features. The x64 installer automatically removes an existing 32-bit Win7 installation. Uninstalling stops and removes the lock-screen service and firewall rules.
- **Portable:** unzip `OpenSynergy-<version>-win32-portable.zip` or `OpenSynergy-<version>-win64-portable.zip` and run `OpenSynergy.exe` (the CLI `open-synergy-cli.exe` is included in the same folder).

### Linux

Build `open-synergy-cli` from source (see [Linux (X11 CLI)](#linux-x11-cli)) and install `xclip` if you want X11 clipboard synchronization.

## Usage

### Quick start (GUI)

OpenSynergy uses a **unified single-window desktop workspace** on both macOS and Windows with five sidebar views — **Overview** (`Cmd/Ctrl+1`), **Screens & Devices** (`Cmd/Ctrl+2`), **Settings** (`Cmd/Ctrl+3`), **Logs** (`Cmd/Ctrl+4`), and **Help & Guide** (`Cmd/Ctrl+5`) — plus a persistent top-right **Save Config** & **Start / Stop Sharing** bar and unified **Service / View / Tools / Help** menus.

The GUI is **bilingual (`zh-CN` / `en-US`)**: it auto-detects your system language and can be switched **live (without restart, auto-saved)** from **Overview → Quick Controls**, **Settings → General & System**, the **View → Language** menu (**视图 → 界面语言 / Language**), or the **Menu Bar / System Tray** menu.

Before the first run:

- **macOS (both host and client):** OpenSynergy needs the Accessibility permission for both capturing and injecting input. Open **System Settings → Privacy & Security → Accessibility**, enable **OpenSynergy**, then quit and relaunch the app. A contextual permission banner appears across views with **Request** and **Open Settings** buttons; the same controls are in **Settings → General & System** and the **Service** menu. After rebuilding or upgrading the `.app`, remove it from the Accessibility list and add it again.
- **Windows:** allow OpenSynergy through Windows Firewall — inbound TCP `24800` (data) and UDP `24801` (optional LAN auto-discovery). The NSIS installer can add these rules automatically. If the capture hook fails to start, or you need to control elevated/administrator windows, run OpenSynergy as administrator (or keep the default lock-screen background service enabled).

Configure the host:

1. Start OpenSynergy on both computers. **Overview** lists all detected network adapters with names and IPs in an always-accessible **LAN IP** dropdown (auto-refreshes on NIC hot-plug, with one-click **Copy** for the selected adapter's IP and **Refresh**) alongside the device's persistent **E2E identity fingerprint**. To restrict Host listening/discovery or Client outbound traffic to a specific NIC (including Ethernet, Wi-Fi, direct cable, VPN, or virtual adapters), select **Bind NIC** under **Settings → Security & Advanced** (defaults to **Auto · All Physical NICs**).
2. On the host (**Overview**): select **Host (Server)** in the role switcher, set your local name (e.g. `MacPC`) and port `24800` (default), review optional security/clipboard/edge settings under **Settings**, and click **Save Config** (`Cmd/Ctrl+S`).
3. On the host: click **Start Sharing** (`Cmd/Ctrl+R`) in the top-right action bar (or **Service → Start Sharing**).
4. Add and arrange clients on the unified **Screens & Devices** page (`Cmd/Ctrl+2`):
   - **One-click approval (easiest):** start the client and connect to the host; a top contextual banner displays the incoming client's name, IP, resolution, and fingerprint — click **Approve & Add** to register and trust it automatically.
   - **Manual:** enter the client's exact name (case-sensitive) and optional note/IP in the inline **Managed Devices** bar and click **Add / Update**.
   - **Arrange & tune live:** drag screen blocks on the interactive canvas above (auto-snaps on release, never overlaps) or click **← Left / → Right / ↑ Above / ↓ Below** to place flush against the host. Select any client row or screen block to tune live per-client options (`Ctrl ↔ Cmd` swap, vertical/horizontal scroll inversion, cursor speed). Bright-green thick edges mark crossable boundaries; the host screen is marked `★`.

Configure the client:

5. On the client (**Overview**): select **Client** in the role switcher, pick an online host from the inline **LAN Hosts** dropdown (click **Scan** then **Use**, sorted with same-subnet wired hosts first) or enter the host LAN IP manually (comma-separated fallback IPs such as `10.0.0.1, 192.168.1.20` are supported for multi-NIC hosts). If Pairing Mode is enabled on the host, enter the 6-digit PIN under **Settings → Security & Advanced**. Click **Save Config**, then click **Start Sharing**.
   - Clients automatically track multi-NIC and DHCP IP changes when discovery is enabled (racing reachable IPs of the pinned server fingerprint) and reconnect with exponential backoff if the link drops.
   - Real multi-monitor screen geometry is reported on handshake and synced live if monitors or resolutions change.

Using it:

6. Move the host pointer against a bright-green edge to enter the client; move it back through the corresponding edge to return. While a client is controlled, the host pointer is parked at the host screen center and hidden (using a crash-safe layered shield window on Windows).

### Global hotkeys & ergonomics

When **Hotkeys** (`hotkeys=1`, enabled by default) is active on the host:

| Hotkey | Action |
| --- | --- |
| `Ctrl+Alt+Esc` | Emergency return to host & release all pressed keys/buttons |
| `Ctrl+Alt+1` … `Ctrl+Alt+9` | Jump directly to screen #1 (host) or client #2…#9 |
| `Ctrl+Alt+Arrow` | Jump to the adjacent screen in that direction |

Additional ergonomic controls available in **Screens & Devices** and **Settings → Input & Clipboard**:

- **Per-client overrides:** `Ctrl ↔ Cmd` swap (ideal between macOS and Windows), vertical scroll inversion, horizontal scroll inversion, and mouse speed scale (`0.25x`–`4.0x`).
- **Anti-accident edge switching:** Dead Corners (`deadCornerPx`, default `32` px), Edge Switch Delay (`switchDelayMs`), Require Alt/Ctrl (`switchRequireMod`), and Double-Tap Edge (`doubleTapEdge`).
- **Tray & lifecycle:** Close-to-tray (macOS Menu Bar / Windows System Tray), Launch at Login, Auto-Start Sharing, Wake-on-Enter, Visual Switch Cue, and timestamped log filtering/export.

### Clipboard sync & cross-machine drag-and-drop

Enable **Clipboard Sync** (**Overview → Quick Controls**, **Settings → Input & Clipboard**, menu **Tools → Clipboard Sync (Live)**, or `clipboard=1` in the config file) on **both** ends. It is on by default.

- **Streaming, low-RAM I/O:** text, images (PNG; Windows writes `CF_DIB` + PNG, and text + image can coexist), and files/folders stream directly between disk and socket in bounded chunks (~2 MB peak RAM, safe for large transfers even on 32-bit Windows 7).
- **Per-type filters & controls:** independently enable/disable Text (`clipSyncText`), Images (`clipSyncImage`), and Files (`clipSyncFiles`); monitor live transfer progress and cancel in-flight transfers from the UI.
- **Optional Lazy (metadata-first) pull:** enable `clipLazy=1` so items larger than `clipLazyThresholdKB` (default `512` KB) announce metadata first and are pulled only when requested.
- **Received files:** staged under a user-private directory (Linux/macOS: `$XDG_RUNTIME_DIR` or `~/.cache/OpenSynergy-Clipboard/` with `0700` permissions; Windows: `%LOCALAPPDATA%\Temp\OpenSynergy-Clipboard`, including when running under the `LocalSystem` lock-screen service via active console user impersonation) keeping only the two most recent transfers, then placed on the local clipboard — just paste.
- **Cross-machine file drag-and-drop (`dragDrop=1`):** hold left click while dragging files across a shared bright-green edge to stream them to the target machine.
- **Size limit:** defaults to 100 MB (`clipboardMaxMB`, max `1024`). Bulk clipboard/drag traffic uses bounded low-priority frames so keyboard and mouse latency stays responsive.
- macOS may ask for file-access permission when reading files from Desktop, Documents, or Downloads; allow it.

### Windows lock screen / UAC support (background service)

Windows isolates the lock screen, the login screen and UAC prompts in the `WinSta0\Winlogon` secure desktop, where a normal process (even an administrator) cannot inject input. To keep controlling a Windows machine at the lock screen:

1. Open OpenSynergy on Windows, configure role, name, port, security and host IP, and click **Save Config**.
2. **Start Sharing** uses the Lock-Screen Background Service by default on Windows (`windowsService=1`, configurable in **Settings → General & System** and toggleable from **Overview → Quick Controls**); you can also manage it manually from **Service → Enable/Stop Lock-Screen Background Service** (**服务 → 启用/停止锁屏后台服务**). Accept the UAC prompt when asked (cancelling offers a fallback to standard foreground mode without lock-screen support).
   - The installed Windows service is named `OpenSynergy` (`LocalSystem`, starts automatically at boot).
   - The service runs in Session 0 and launches `open-synergy-cli.exe --service-worker` as `SYSTEM` (with `TokenUIAccess=1` where permitted) in the active interactive console session (`WTSGetActiveConsoleSessionId`).
   - Input capture and injection threads follow desktop switches between `Default` and `Winlogon` via `OpenInputDesktop` + `SetThreadDesktop`, and the GUI displays live connection status (`service.status`) and worker logs (`service.log`). Clipboard sync is skipped on the lock-screen desktop to avoid leaking clipboard content, and re-attaches cleanly to the `Default` desktop after logon.
   - The service binary (`open-synergy-cli.exe`), configuration (`open-synergy.conf`), and identity key (`identity.key`) are automatically isolated into ACL-locked `%ProgramData%\OpenSynergy\` (writable only by `SYSTEM` and `Administrators`, rejecting symlinks/reparse points); service logs are written to `%ProgramData%\OpenSynergy\service.log`.
   - Received clipboard and drag-and-drop files are written to the active console user's private `%LOCALAPPDATA%\Temp` via `WTSQueryUserToken` impersonation instead of `C:\Users\Public`.
3. After changing the configuration and clicking **Save Config**, OpenSynergy prompts to restart the running service immediately so the new settings take effect (you can also stop and restart it manually from **Service → Stop / Start Lock-Screen Service**).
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

`open-synergy-cli` is the headless executable (`build/open-synergy-cli` on macOS, `build-linux/open-synergy-cli` on Linux, `open-synergy-cli.exe` on Windows). It is useful for Linux X11 sessions, scripting, debugging, and permission-free testing.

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
| `--server-host <ip>` | Host address (client role; supports comma-separated fallback IPs e.g. `10.0.0.1,192.168.1.20`) |
| `--listen-host <ip>` | Listen address (server role; default `0.0.0.0`) |
| `--interface <nic\|ip>` | Bind Host listening/discovery or Client outbound traffic to a specific NIC ID, display name, or IPv4 (or `auto` for all physical NICs) |
| `--list-interfaces` | Print all detected IPv4 network interfaces with type, subnet, broadcast, gateway, metric, and priority score, then exit |
| `--backend real\|null` | Input backend (`null` = no real capture/injection, for testing) |
| `--no-clipboard` | Disable clipboard sync (text / images / files) |
| `--no-encryption` | Disable OSE2/Noise_XX E2E encryption (plaintext debug mode) |
| `--require-pairing` | Require 6-digit PIN or trusted peer fingerprint |
| `--pin <6-digits>` | Pairing PIN (server expected PIN / client PIN) |
| `--no-discovery` | Disable UDP LAN auto-discovery |
| `--dead-corner <px>` | Dead corner size at screen edges in pixels (default `32`) |
| `--switch-delay <ms>` | Dwell delay before edge switching in milliseconds |
| `--language auto\|zh\|en` | Preferred UI language saved in config (`auto`, `zh`, or `en`) |
| `--client <name>=<x>,<y>,<w>,<h>@<ip>[:<port>]` | Add or update a client screen in the layout |
| `--demo` | Synthesize mouse/keyboard events (null-backend integration demo) |
| `--install-service` / `--uninstall-service` / `--start-service` / `--stop-service` / `--restart-service` | Windows only: manage the lock-screen background service (elevated) |
| `--help` | Show all options |

`--backend real` is the default and uses real capture/injection. Note that the GUI saves to `~/.open-synergy.conf`, while the CLI defaults to `./open-synergy.conf`; pass `--config ~/.open-synergy.conf` to reuse the GUI configuration.

## Configuration file

The GUI and CLI share the same UTF-8 INI format, saved atomically. The GUI stores it at `~/.open-synergy.conf` (`%USERPROFILE%\.open-synergy.conf` on Windows), alongside the persistent X25519 identity key at `~/.open-synergy.key`.

```ini
[app]
role=server
name=MyMac
listen=0.0.0.0
networkInterface=
port=24800
serverHost=192.168.1.20
serverPort=24800
backend=real
clipboard=1
clipboardMaxMB=100
clipSyncText=1
clipSyncImage=1
clipSyncFiles=1
clipLazy=0
clipLazyThresholdKB=512
deadCornerPx=32
switchDelayMs=0
switchRequireMod=0
doubleTapEdge=0
hotkeys=1
autoStartSharing=0
launchAtLogin=0
closeToTray=1
wakeOnEnter=1
visualSwitchCue=1
dragDrop=1
windowsService=1
language=auto
encryption=1
requirePairing=0
discovery=1
discoveryPort=24801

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
swapCmdCtrl=1
invertScrollV=0
invertScrollH=0
mouseScale=1

[trusted]
"WinPC"=a1b2c3d4e5f67890a1b2c3d4e5f67890a1b2c3d4e5f67890a1b2c3d4e5f67890
```

| Key | Meaning |
| --- | --- |
| `role`, `name` | `server` or `client`; case-sensitive screen name |
| `listen`, `networkInterface`, `port` | Host listen address (`0.0.0.0`), optional pinned network interface (empty/`auto` = all physical NICs; or stable NIC ID/GUID, display name, or IPv4 for both Host & Client), and TCP port (default `24800`) |
| `serverHost`, `serverPort` | Host address (or comma-separated fallback IPs for multi-NIC hosts) and port used by a client |
| `backend` | `real` (default) or `null` (virtual test backend) |
| `clipboard`, `clipboardMaxMB` | Master clipboard sync toggle (default `1`) and per-transfer limit in MB (default `100`, max `1024`) |
| `clipSyncText`, `clipSyncImage`, `clipSyncFiles` | Per-type clipboard filters (all default `1`) |
| `clipLazy`, `clipLazyThresholdKB` | Metadata-first lazy clipboard pull toggle (default `0`) and size threshold in KB (`16`–`65536`, default `512`) |
| `deadCornerPx`, `switchDelayMs`, `switchRequireMod`, `doubleTapEdge` | Anti-accident edge switching controls (`0`–`300` px, `0`–`2000` ms, require Alt/Ctrl, double-tap edge) |
| `hotkeys` | Enable global host hotkeys (default `1`) |
| `autoStartSharing`, `launchAtLogin`, `closeToTray` | Startup and menu bar / system tray behavior |
| `wakeOnEnter`, `visualSwitchCue`, `dragDrop` | Wake remote display on enter, visual switch-cue overlay, cross-machine file drag-and-drop |
| `windowsService` | Windows only: launch via the `LocalSystem` lock-screen/UAC background service by default on Start Sharing (default `1`) |
| `language` | `auto` (default), `zh`, or `en` |
| `encryption`, `requirePairing`, `pairingPin`, `identityKeyPath` | Noise_XX E2E encryption (default `1`), PIN/TOFU pairing mode, optional 6-digit PIN, custom identity key file path |
| `discovery`, `discoveryPort` | UDP LAN auto-discovery toggle (default `1`) and UDP port (default `24801`) |
| `[screen "<name>"]` | Screen rectangle (`x`, `y`, `w`, `h`, `ip`, `port`, `host=1\|0`) plus per-client `swapCmdCtrl`, `invertScrollV`, `invertScrollH`, `mouseScale` (`0.25`–`4.0`) |
| `[trusted]` | Quoted & escaped trusted peer 256-bit SHA-256 key hashes (`"<peerName>"=<64-hex>`) for TOFU pinning (legacy short fingerprints remain backward-compatible on read) |

## Architecture

```
src/core/         Protocol codec (12-byte header + streaming OSCB) / Noise_XX crypto
                  (X25519 + ChaCha20-Poly1305 + SHA-256/HKDF) / UDP LAN discovery /
                  TCP networking / layout geometry / config / engine / HID key map /
                  streaming clipboard & drag-and-drop / leveled logger
src/platform/     Platform interfaces: IScreenInfo / IInputInjector / IInputCapture / IClipboard
  macos/          CGEventTap capture, CGEvent injection, multi-monitor, permissions, NSPasteboard
  windows/        WH_KEYBOARD_LL / WH_MOUSE_LL hooks, SendInput (VIRTUALDESK), shield cursor hide,
                  clipboard, LocalSystem lock-screen service
  linux/          X11 / XTest / XRandR / XFixes capture & injection, xclip clipboard (Null fallback)
src/app/          CLI, shared GuiModel & bilingual I18n, macOS AppKit GUI, Windows Win32 GUI, Info.plist
tests/            Protocol, RFC crypto vectors, discovery, layout, keymap, config, GUI model,
                  and two-engine encrypted loopback / streaming clipboard / drag-drop tests
cmake/            MinGW-w64 cross toolchain files (Win7 i686, Win10/11 x86_64)
scripts/          macOS packaging, native MSVC build, and MinGW-w64 Windows cross-build scripts
packaging/        NSIS MUI2 installer, Windows VERSIONINFO .rc, ComCtl32 v6 manifest, app/tray icons
.github/workflows GitHub Actions CI across macOS Universal, Linux X11, and Windows x86/x64
.devcontainer/    Codespaces environment for Windows cross-builds
```

- **Canonical key mapping:** the wire protocol uses USB HID usage codes (`src/core/KeyMap.cpp`) plus a Unicode codepoint fallback (`KeyUnicode`) so macOS virtual key codes, Windows scan codes, and Linux X11 KeySyms translate cleanly.
- **Coordinate space:** mouse events use absolute coordinates inside the target screen's virtual desktop space (spanning all monitors on that machine), independent of pointer acceleration on either end.
- **Encrypted transport (`OSE2`):** after TCP connect, peers perform an authenticated Noise_XX + CPace-X25519 PAKE handshake (X25519 + Elligator2 + ChaCha20-Poly1305 + SHA-256/HKDF) with client-side 256-bit server key pinning before Msg 3 and post-`(se, ss)` AEAD proof-of-possession, then wrap all subsequent frames in AEAD packets with monotonic 64-bit nonces.
- **Single-owner state machine:** `Engine` (`src/core/Engine.cpp`) owns switching state, hotkeys, multi-monitor geometry updates, and streaming clipboard/drag workers (`src/core/EngineClipboard.cpp`). Clients are stateless injection endpoints.

## Testing

```sh
cmake --build build && ./build/synergy-tests   # macOS
ctest --test-dir build --output-on-failure     # same tests via CTest
```

On Linux: `ctest --test-dir build-linux --output-on-failure`. For MSVC: `ctest --test-dir build-win -C Release --output-on-failure`. Cross-builds also emit `build-win-cross/synergy-tests.exe` and `build-win-cross-x64/synergy-tests.exe`.

Test suite coverage (`tests/test_main.cpp`, verified under Debug ASan+UBSan, ThreadSanitizer, and Release):

- Frame codec & incremental `FrameParser` (fragmented feeds, buffer caps, UTF-8 safe truncation, bad headers)
- Cryptographic RFC test vectors (FIPS 180-4 SHA-256, RFC 2104 HMAC-SHA256, RFC 5869 HKDF, RFC 7748 X25519, RFC 8439 ChaCha20-Poly1305), Elligator2 CPace-X25519 commutativity, `0600` identity persistence, and live `"OSE2"` handshake security (PIN verification, MITM server key mismatch rejection, forged Msg 3 rejection)
- UDP LAN discovery beacon validation & concurrent start/probe/stop safety
- Layout multi-neighbor edge crossing, L-shaped subtree resize, multi-client snapping, and overlap avoidance
- Cross-platform HID, Windows NumLock/scan-code, and Linux X11 level-0 numpad key maps
- Atomic UTF-8 INI config round-trip, INI injection defense, UTF-8 BOM, unknown section isolation, and `NaN`/`Inf` resilience
- Two-engine encrypted loopback integration & TSan concurrency stress tests (edge switching, dead corners, host-origin modifier auto-repeat non-sticking, hotkeys, Ctrl↔Cmd swap, scroll inversion, TOFU server pinning, one-click fingerprint-verified approval)
- Streaming clipboard (`OSCB`) security & I/O (32-bit overflow & OOM DoS defense, sequence validation, strict hash verification, mid-stream file-error abort, incomplete dir cleanup, fast copy-and-leave, non-drag gating, lazy pull, and cross-machine drag-and-drop)
- Shared `GuiModel` navigation schema, bilingual formatters, canvas math, anchor-based `LayoutDragSession` regression suite (120 Hz micro-step drag escape, edge sliding, click-jitter immunity, cancel rollback, minimum visual hit-test), bilingual `I18n` helpers, and concurrent `Logger::setSink(nullptr)` UAF regression
- Multi-NIC compatibility suite: adapter priority ranking (wired Ethernet > Wi-Fi > bridge > link-local > virtual > VPN > fake-IP TUN), stable ID/GUID/IP/display-name resolution, CIDR subnet matching & affinity ranking, host-list splitting, `networkInterface` config persistence, backwards-compatible multi-IP UDP beacon codec, parallel Happy-Eyeballs `connectToAny` racing past blackholed IPs with outbound NIC binding, strict server NIC isolation (no silent `0.0.0.0` fallback), multi-host encrypted failover, and `GuiModel` NIC label formatters
- Non-blocking TCP connect and mid-flight handshake cancellation latency

## Known limitations

- **Keyboard layouts & IME:** keys transfer as USB HID usage codes with Unicode codepoint fallback, so standard non-ASCII characters work, but live cross-machine IME pre-edit composition is not synchronized.
- **Windows:** **Start Sharing** runs via the `LocalSystem` lock-screen service by default (`windowsService=1`), enabling control at the lock screen, login screen, and UAC prompts (`Ctrl+Alt+Del` remains restricted by Windows security policy). When switched to standard foreground mode, Windows blocks injection into the UAC secure desktop, lock/login screen, and higher-integrity processes (UIPI).
- **macOS:** the lock screen / login window cannot be controlled. Release bundles are ad-hoc signed and not Apple-notarized (right-click → **Open** on first launch).
- **Linux:** currently CLI-only with an X11 (`XTest`/`XRandR`/`XFixes`) backend; Wayland sessions require XWayland until native `libei` / XDG RemoteDesktop Portal support is added.
- **Clipboard size:** content larger than `clipboardMaxMB` (default 100 MB, max 1024 MB) is not synced.

## Security notes

Starting in **0.0.3**, OpenSynergy uses the hardened **`OSE2`** end-to-end encrypted transport (**Noise_XX + CPace-X25519 PAKE + ChaCha20-Poly1305 AEAD + 256-bit SHA-256 TOFU server key pinning**) by default for all keyboard, mouse, clipboard, and drag-and-drop traffic:

- **Upgrade note:** `OSE2` replaces the legacy `OSE1` handshake from v0.0.2 to prevent active MITM offline PIN brute-forcing and enforce full client static key proof-of-possession before handshake completion. Upgrade both Host and Clients together to **0.0.3 or later** when using encryption (plaintext mode `encryption=0` / `--no-encryption` remains available for local debugging).
- **Pairing & Rate Limiting:** on shared networks, enable Pairing Mode (`requirePairing=1` / `--require-pairing`) for CPace 6-digit PIN pairing or fingerprint-checked one-click host approval, backed by per-IP authentication rate limiting.
- **OS-level Isolation:** identity keys and POSIX configs are saved atomically with `0600` permissions; POSIX clipboard staging uses user-private `0700` directories; the Windows `LocalSystem` lock-screen service runs from ACL-locked `%ProgramData%\OpenSynergy\bin\` and stages files into the active user's private `%LOCALAPPDATA%\Temp`.

## Roadmap

Shipped in **0.0.6**: comprehensive multi-NIC adaptation and compatibility across macOS, Windows (7 SP1 x86 & 10/11 x64), and Linux — structured cross-platform network interface discovery and priority ranking (macOS `SystemConfiguration` + RFC 3927 `/32` link-local normalization, Windows `GetAdaptersAddresses` gateway + `Ipv4Metric`, Linux `sysfs` + `/proc/net/route`); per-interface bound UDP broadcast & probe sockets (`IP_BOUND_IF` / `IP_UNICAST_IF` / `SO_BINDTODEVICE`) with joint `poll`/`select` receive, strict server NIC isolation, same-subnet probe reply affinity, and backwards-compatible multi-IP beacon extensions; Happy-Eyeballs parallel multi-address `TcpConnection::connectToAny` (supporting comma-separated fallback `serverHost` lists and preventing blackholed NICs from starving reachable NICs) plus fingerprint-verified multi-NIC failover without ping-ponging; `networkInterface` config persistence with CLI `--interface` and `--list-interfaces`; unified macOS/Windows GUI NIC/IP dropdown on Overview (with per-adapter copy & 3-second hot-plug auto-refresh) and **Bind NIC** selector in **Settings → Security & Advanced** (supporting physical, direct-cable, VPN, and virtual adapters with offline-bind protection); expanded automated regression suite to **290 assertions** verified under Release, ASan+UBSan, and TSan.

Shipped in **0.0.5**: complete cross-platform desktop UI & UX overhaul — replaced fragmented multi-window popups with a unified single-window desktop utility architecture across macOS (AppKit with native Light/Dark mode semantic surfaces, translucent sidebar, and SF Symbols) and Windows (modern flat white cards on light neutral canvas, double-buffered custom sidebar, segmented controls, and accented primary CTA, 100% Windows 7 SP1 x86 & Windows 10/11 x64 compatible); unified 5-page sidebar navigation (**Overview**, **Screens & Devices**, **Settings**, **Logs**, **Help & Guide**) with persistent top header (**Save Config** + unsaved-change indicator + **Start/Stop Sharing**), live sidebar status card, and global contextual banners (accessibility / client approval / clipboard progress); merged **Screen Layout** and **Controlled Machines** into a single cohesive **Screens & Devices** workspace with upgraded blueprint canvas & live per-client options; organized **Settings** into 3 clean category tabs (**General & System**, **Input & Clipboard**, **Security & Advanced**); unified top menu bars (**Service / View / Tools / Help**), keyboard shortcuts (`Cmd/Ctrl+1..5`, `Cmd/Ctrl+,`, `Cmd/Ctrl+R`, `Cmd/Ctrl+S`, `Cmd/Ctrl+E`, `F1`), and Menu Bar / System Tray menus; shared navigation schema & UI formatters in `GuiModel` with automated test suite expanded to **250 assertions**.

Shipped in **0.0.4**: Windows Lock-Screen & UAC service UX and reliability overhaul — default-on `windowsService=1` mode on **Start Sharing** (with one-click foreground fallback on UAC cancel and immediate restart prompt after saving config), live service telemetry (`service.status`) and incremental worker log streaming (`service.log`) directly in the Windows GUI & tray, `TokenUIAccess=1` worker launch with graceful fallback, 2-second transient console session loss tolerance, STA COM + `SEE_MASK_NOASYNC` Win7-safe UAC elevation, `%TEMP%\OpenSynergy-crash.log` diagnostics, `WinSta0` recovery & faster `Winlogon` desktop switching + non-zero mouse nudge display wake; shared anchor-based `LayoutDragSession` for smooth macOS & Windows screen layout dragging (escaping magnetic snap traps on high-frequency trackpads/mice, click-jitter immunity, cancel rollback); removed `ScrollLock` cursor-lock hijacking so `ScrollLock` forwards normally; expanded automated test suite to **237 assertions**.

Shipped in **0.0.3**: comprehensive P0–P2 security, concurrency, and stability hardening — `OSE2` (CPace-X25519 PAKE + strict Msg 3 confirmation + 256-bit TOFU server key pinning), hardened Windows `LocalSystem` service binary/config/temp isolation & GDI+ safe loading, event-driven Linux `XFixes` clipboard + safe `fork/execvp("xclip")` with full `TARGETS` support, X25519 UB fix, serialized cursor transitions & non-sticking host modifier auto-repeat, multi-neighbor & L-shape layout engine, macOS/Windows GUI thread-safety & live language switching (`auto`/`zh`/`en`) polish, NSIS x64 upgrade/uninstall & MSVC manifest fixes, and ASan/UBSan/TSan CI verification (224 regression checks).

Shipped in **0.0.2**: Noise_XX E2E encryption & PIN/TOFU pairing, UDP LAN auto-discovery & one-click host approval, multi-monitor virtual desktop & hot geometry sync, per-client Ctrl↔Cmd swap / scroll inversion / mouse speed scaling, dead corners & edge switch delay / modifier / double-tap, global hotkeys, Menu Bar / System Tray & launch at login, zero-RAM streaming clipboard & lazy pull, cross-machine file drag-and-drop, Linux X11 CLI backend, macOS Universal Binary, bilingual zh/en UI, custom app/tray branding, and GitHub Actions CI.

Future exploration: native Wayland (`libei` / XDG RemoteDesktop Portal), native Linux GUI, and OS-level delayed clipboard rendering (`WM_RENDERFORMAT` / `NSPasteboardItemDataProvider`).

## Disclaimer

OpenSynergy is an independent open-source project. It is not affiliated with, endorsed by, or connected to Symless Ltd or the Synergy project; "Synergy" is a trademark of Symless Ltd. OpenSynergy is a from-scratch implementation inspired by the same use case, uses its own wire protocol, and cannot interoperate with Synergy, Barrier or Deskflow.

## License

OpenSynergy is licensed under the **GNU General Public License v3.0 (GPL-3.0)**. See [LICENSE](LICENSE) for the full license text.

Copyright (C) 2026 dtcjf.
