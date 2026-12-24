<p align="center">
  <img src="packaging/assets/OpenSynergy-logo.png" width="128" height="128" alt="OpenSynergy Logo">
</p>

# OpenSynergy

[English](README.md) | [简体中文](README.zh-CN.md)

[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)

OpenSynergy 是一款轻量级、开源的局域网键鼠共享工具（软件 KVM）。把一套物理键盘鼠标接在主机上，即可用它控制多台 macOS 与 Windows 电脑：光标移动到共享屏幕边缘时，焦点自动切换到相邻电脑。

本项目是采用 C++17 从零实现的独立项目，复刻 Synergy 风格的核心功能集，不依赖第三方库。当前版本：**0.1.0**。

## 目录

- [功能](#功能)
- [支持的平台](#支持的平台)
- [从源码构建](#从源码构建)
- [安装](#安装)
- [使用](#使用)
- [配置文件](#配置文件)
- [架构](#架构)
- [测试](#测试)
- [已知限制](#已知限制)
- [安全说明](#安全说明)
- [路线图](#路线图)
- [免责声明](#免责声明)
- [许可证](#许可证)

## 功能

- **键鼠共享与扩展设备支持** —— 转发鼠标移动、左/右/中键及**侧键（Mouse 4/5 前进后退）**、拖拽、**高精度平滑滚轮（修正 macOS ↔ Windows 水平滚轮方向）**，以及全键盘、**F13–F24、菜单键与多媒体键（音量/静音/播放暂停/切歌）**。
- **跨平台效率增强** —— 支持按被控机独立配置 **Ctrl ↔ Cmd 互换（macOS ↔ Windows 无缝复制粘贴）**、垂直/水平滚轮翻转、指针速度倍率；提供**死角保护（Dead Corners）**、**边缘切换延迟**、**按住 Alt/Ctrl 切屏**、**双击边缘切屏**，以及全局快捷键（`ScrollLock` 锁定屏幕、`Ctrl+Alt+Esc` 紧急回主机、`Ctrl+Alt+1..9` / 方向键直切屏幕）。
- **端到端加密与零配置局域网发现** —— 内置零依赖 **Noise_XX（X25519 + ChaCha20-Poly1305 + SHA-256）端到端加密**与持久化设备指纹，支持 **6 位 PIN 配对 / TOFU 信任列表**及主机端**新设备一键批准加入**；支持 **UDP 局域网自动发现**与 DHCP IP 变化自动追踪。
- **流式零内存放大剪贴板与跨机文件拖拽** —— 文本、图片（支持图文共存）及大文件直接从磁盘流式分块传输（峰值内存仅约 2 MB，32 位 Windows 7 也可稳定传输数百 MB 文件）；支持按类型过滤、传输进度与取消、可选 **按需延迟拉取（Lazy）** 模式，以及**跨机文件拖拽**。
- **多显示器与视觉辅助** —— 支持 macOS / Windows / Linux 多显示器虚拟桌面与热插拔分辨率实时同步、切入自动唤醒黑屏、切屏光环视觉提示，以及 Windows 主机切出时自动隐藏本地光标。
- **常驻托盘、开机自启与双语界面** —— macOS 顶部状态栏与 Windows 系统托盘常驻、关闭隐藏到托盘、登录开机自启、打开软件自动共享、中英双语（`zh-CN` / `en-US`）实时切换、日志时间戳与分级导出。
- **Windows 锁屏与 UAC 服务** —— 可选 `LocalSystem` 后台服务，支持锁屏、登录界面及 UAC 弹窗下继续控制（含 GUI 一键启停与卸载）。
- **跨平台支持** —— 支持 macOS（Apple Silicon 及 Universal `arm64+x86_64`）、Windows 7 SP1 x86、Windows 10/11 x64 与 Linux（X11/XTest/XRandR/XFixes CLI）。

## 支持的平台

| 平台 | 架构 | 说明 |
| --- | --- | --- |
| macOS 11+ | arm64 / Universal (`arm64+x86_64`) | 原生 `.app`（含菜单栏常驻与 `.icns` 图标）；`CGEventTap` 捕获、`CGEvent` 注入、多显示器支持；需要「辅助功能」权限 |
| Windows 7 SP1 | 32 位 (x86) | 低级钩子（`WH_KEYBOARD_LL` / `WH_MOUSE_LL`）捕获、`SendInput`（含 `MOUSEEVENTF_VIRTUALDESK` 多屏）注入；静态 CRT，含 ComCtl32 v6 清单与托盘 |
| Windows 10 / 11 | 64 位 (x64) | 同一套代码；UCRT 随系统自带 |
| Linux | x86_64 / arm64 | X11（`XTest` / `XRandR` / `XFixes`）CLI 后端（无 X11 开发库时自动回退为 `null` 测试后端） |

macOS 与 Windows 都支持主机和被控机两种角色。

## 从源码构建

环境要求：CMake 3.20+、C++17 编译器及对应平台 SDK。仅支持 macOS（Apple Silicon）与 Windows（x86/x64）目标。

CMake 选项：

| 选项 | 默认值 | 说明 |
| --- | --- | --- |
| `OPEN_SYNC_BUILD_GUI` | `ON` | 构建原生 GUI 程序 |
| `OPEN_SYNC_BUILD_TESTS` | `ON` | 构建 `synergy-tests` 测试程序 |

### macOS（Apple Silicon）

需要 Xcode Command Line Tools（`xcode-select --install`）。

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/synergy-tests        # 单元 + 回环集成测试
open build/OpenSynergy.app
```

构建产物：`build/OpenSynergy.app`（GUI）、`build/open-synergy-cli`（CLI）和 `build/synergy-tests`。

生成发布包与压缩包：

```sh
scripts/package-macos.sh
```

脚本会执行构建与测试、对 `build/OpenSynergy.app` 做 ad-hoc 签名，并生成 `dist/OpenSynergy.app` 与 `dist/OpenSynergy-macOS-arm64.zip`。

### Windows 7 SP1 x86（MSVC 本机构建）

需要 **Visual Studio 2019 (v142)** 及「使用 C++ 的桌面开发」工作负载，以及 CMake 3.20+。VS2022 已放弃 Windows 7 目标，不能用于此构建。在 PowerShell 中运行：

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-windows.ps1
```

脚本以 `-A Win32`、静态 CRT（`/MT`）配置，构建到 `build-win/` 并运行测试（`ctest`）。x86 可执行文件（`OpenSynergy.exe`、`open-synergy-cli.exe`）以静态 CRT 构建到 `build-win/`，因此在干净的 Windows 7 SP1 机器上无需安装 VC++ 运行库即可运行。发布前请务必在真实 Windows 7 SP1 机器上实测生成的二进制。

### 交叉编译 Windows 安装包（MinGW-w64 + NSIS）

在 Linux（Debian/Ubuntu 或 GitHub Codespaces）或 macOS 上，使用 MinGW-w64 与 NSIS 即可交叉编译 Windows 安装包与便携版压缩包。推荐用这种方式生成发布包。

依赖（Debian/Ubuntu）：

```sh
sudo apt-get install -y \
  g++-mingw-w64-i686 g++-mingw-w64-i686-posix binutils-mingw-w64-i686 \
  g++-mingw-w64-x86-64 g++-mingw-w64-x86-64-posix binutils-mingw-w64-x86-64 \
  cmake nsis zip file
```

macOS：`brew install mingw-w64 cmake nsis zip`。在 Debian/Ubuntu 上，构建脚本会自动通过 `apt-get` 安装缺失的工具。

**GitHub Codespaces：** 仓库自带 `.devcontainer/`，已预装 i686/x86_64 的 MinGW-w64（posix 线程模型）工具链与 NSIS。为本仓库打开 Codespace（或执行 `gh codespace create -R dtcjf/open-synergy -b main`），然后在仓库根目录运行：

```sh
./scripts/build-windows-cross.sh       # Windows 7 SP1 x86
./scripts/build-windows-cross-x64.sh   # Windows 10/11 x64
```

脚本工作内容：

- **`build-windows-cross.sh`（Win7 x86）** 使用 `cmake/mingw-i686-win7.cmake` 配置（`_WIN32_WINNT=0x0601`、子系统版本 6.1、静态链接 `libgcc`/`libstdc++`/`libwinpthread`、使用系统 `msvcrt.dll` CRT）。打包前会审计 PE 头：x86 机器类型、子系统版本 6.1、无 `api-ms-win-*` / VC++ / libstdc++ / libwinpthread 导入。产物：
  - `dist/OpenSynergy-0.0.1-win7-x86-setup.exe` —— NSIS 安装包（管理员安装、开始菜单快捷方式、卸载项）
  - `dist/OpenSynergy-0.0.1-win32-portable.zip` —— 免安装版
- **`build-windows-cross-x64.sh`（Win10/11 x64）** 使用 `cmake/mingw-x86_64-win10.cmake` 配置，静态链接 `libgcc`/`libstdc++`/`libwinpthread`，子系统版本 6.1。PE 审计：x86_64、子系统 6.1、无 `VCRUNTIME` / `MSVCP` / libstdc++ / libwinpthread 导入（允许 UCRT `api-ms-win-crt-*` 导入，Windows 10/11 自带）。产物：
  - `dist/OpenSynergy-0.0.1-win10-x64-setup.exe` —— NSIS 安装包（安装到 `Program Files\OpenSynergy`，使用 64 位注册表视图；检测到旧的 32 位 Win7 版会先静默卸载）
  - `dist/OpenSynergy-0.0.1-win64-portable.zip` —— 免安装版
- 两个脚本都支持 `VERSION=<version>`（默认 `0.0.1`）与 `SKIP_PACKAGE=1`（跳过 NSIS/zip 打包），并打印安装包的 SHA-256 校验值。

如果不使用封装脚本，也可手动交叉配置：

```sh
cmake -S . -B build-win-cross -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-i686-win7.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build-win-cross -j
cmake -S . -B build-win-cross-x64 -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-x86_64-win10.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build-win-cross-x64 -j
```

PE 审计不是运行验证 —— 发布前请在真实的 Windows 7 SP1 x86 与 Windows 10/11 x64 机器上分别实测。

## 安装

### macOS

1. 解压 `OpenSynergy-macOS-arm64.zip`（由 `scripts/package-macos.sh` 生成），将 `OpenSynergy.app` 拖入 `/Applications`。
2. 该应用包为 ad-hoc 签名、未经公证。若首次启动被 Gatekeeper 拦截，请右键应用选择「打开」，或在「系统设置 → 隐私与安全性」中允许打开。
3. 授予「辅助功能」权限（参见[快速上手](#快速上手gui)）。

### Windows

- **安装包：** 以管理员身份运行 `OpenSynergy-<version>-win7-x86-setup.exe`（Windows 7）或 `OpenSynergy-<version>-win10-x64-setup.exe`（Windows 10/11）。安装到 `Program Files`，创建开始菜单快捷方式，并写入「应用和功能」卸载项。x64 安装包会先卸载已有的 32 位 Win7 版本。卸载时会自动停止并移除锁屏后台服务。
- **免安装版：** 解压 `OpenSynergy-<version>-win32-portable.zip` 或 `OpenSynergy-<version>-win64-portable.zip`，直接运行 `OpenSynergy.exe`（同目录下包含 CLI `open-synergy-cli.exe`）。

## 使用

### 快速上手（GUI）

首次运行前：

- **macOS（主机与被控机都需要）：** OpenSynergy 捕获与注入输入都需要「辅助功能」权限。请打开「系统设置 → 隐私与安全性 → 辅助功能」，启用 **OpenSynergy**，然后完全退出并重启应用。主窗口会显示权限横幅及「请求授权」「打开系统设置」按钮；「服务」菜单中也有相同操作。重新编译或覆盖 `.app` 后，请先从辅助功能列表中移除再重新勾选。
- **Windows：** 在 Windows 防火墙中允许 OpenSynergy 访问局域网（主机需放行入站 TCP 端口 24800，被控机需能直连主机 IP）。若捕获钩子启动失败，或需要控制高权限/管理员窗口，请以管理员身份运行 OpenSynergy。

配置主机：

1. 两台电脑都启动 OpenSynergy。主窗口会显示**本机局域网 IP**，点击「复制 IP」即可复制。
2. 主机端：**连接配置 → 服务端配置 (主机模式)...** —— 角色选「主机 (Server)」，填写**本机名称**（如 `MacPC`）与端口 `24800`（默认），点击「保存配置」。
3. 主机端：**主机管理 → 控制机器列表...** —— 填入被控机名称（必须与被控机端的**本机名称**完全一致，区分大小写），点击「添加/更新」。
4. 主机端：**主机管理 → 屏幕布局...** —— 将被控机屏幕块拖动到主机屏幕旁（松手自动磁吸对齐，不会重叠），或选中被控机后用「放主机左/右/上/下」快捷按钮一键贴边居中。亮绿色粗边表示可穿越边缘。运行期间修改布局会立即生效；主机屏幕块标有 `★`。
5. 主机端：在主窗口点击「启动共享」（或「服务 → 启动共享」）。

配置被控机：

6. 被控机端：**连接配置 → 客户端配置 (被控机模式)...** —— 角色选「被控机 (Client)」，「本机名称」必须与主机端添加的名称一致，「主机 IP」填主机显示的局域网 IP，端口保持一致；点击「保存配置」，再点击「启动共享」。被控机会主动连接主机，连接断开后自动重连；握手成功后会向主机上报真实屏幕分辨率，主机画布会自动同步尺寸。

使用：

7. 把主机光标推向亮绿色边缘即可切入被控机；把光标从被控机推回对应边缘即可返回主机。控制被控机期间，主机光标被停泊在主机主屏中心并隐藏。

### 剪贴板同步

在**两端**都启用「同步剪贴板（文字/图片/文件）」（菜单「连接配置 → 同步剪贴板（文字/图片/文件）」，或配置文件中的 `clipboard=1`）。该功能默认开启。

- 光标切入被控机时，主机剪贴板自动同步到该被控机；被控机获得焦点期间，主机上新复制的内容也会即时推送。
- 从被控机切回主机（或切到另一台被控机）时，被控机上复制的内容同步到主机，并转发给当前受控的被控机。
- 支持的格式：纯文本（自动转换换行符）、图片（PNG 交换；Windows 侧写入 `CF_DIB` + PNG），以及在访达/资源管理器中复制的文件和文件夹。收到的文件先写入系统临时目录下的 `OpenSynergy-Clipboard/`（只保留最近两次），再以文件形式放入剪贴板，直接「粘贴」即可。
- 单次同步上限默认 100 MB（配置项 `clipboardMaxMB`，最大 1024），超限内容不同步并在日志中提示。传输采用低优先级分块，不影响键鼠延迟。
- macOS 读取「桌面/文稿/下载」中的文件时，系统可能弹出文件访问授权，请允许。

### Windows 锁屏 / UAC 支持（后台服务）

Windows 将锁屏、开机登录界面与 UAC 弹窗隔离在 `WinSta0\Winlogon` 安全桌面中，普通进程（即便是管理员）无法向其注入键鼠事件。如需在锁屏状态下继续控制 Windows 电脑：

1. 在 Windows 端打开 OpenSynergy，配置好角色、名称、端口与主机 IP，点击「保存配置」。
2. 选择「**服务 → 启用锁屏后台服务**」并在 UAC 弹窗中点击「是」（配置窗口中也提供服务按钮）。
   - 安装的 Windows 服务名为 `OpenSynergy`（`LocalSystem`、开机自启）。
   - 服务运行在 Session 0，会自动将工作进程 `open-synergy-cli.exe --service-worker` 以 `SYSTEM` 身份启动到当前活跃交互会话（`WTSGetActiveConsoleSessionId`）。
   - 输入捕获与注入线程通过 `OpenInputDesktop` + `SetThreadDesktop` 自动跟随 `Default` ↔ `Winlogon` 桌面切换；锁屏桌面会跳过剪贴板同步，防止内容泄露。
   - 配置文件会复制到 `%ProgramData%\OpenSynergy\open-synergy.conf`（支持中文用户名及开机未登录状态），运行日志写入 `%ProgramData%\OpenSynergy\service.log`。
3. 修改配置后，请先停止再重新启动服务（「服务 → 停止锁屏后台服务」→「启动锁屏后台服务」）以应用新配置。
4. 也可以在管理员命令行中执行相同操作：

   ```cmd
   open-synergy-cli.exe --install-service --config C:\path\to\.open-synergy.conf
   open-synergy-cli.exe --stop-service
   open-synergy-cli.exe --start-service
   open-synergy-cli.exe --uninstall-service
   open-synergy-cli.exe --restart-service
   ```

5. 卸载 OpenSynergy 时会自动停止并移除该服务。

`Ctrl+Alt+Del` 仍受 Windows 安全策略限制。

### CLI（命令行）

`open-synergy-cli` 是无界面可执行文件（macOS 位于 `build/open-synergy-cli`，Windows 为 `open-synergy-cli.exe`），适合脚本调用、调试以及免权限测试。

```sh
# 主机（演示模式：null 后端 + 合成事件，无需输入权限）
open-synergy-cli --backend null --role server --name HostPC --port 24931 \
  --client 'ClientA=1920,0,1920,1080@127.0.0.1' --demo

# 被控机
open-synergy-cli --backend null --role client --name ClientA \
  --server-host 127.0.0.1 --port 24931
```

| 选项 | 说明 |
| --- | --- |
| `--config <path>` | 配置文件路径（默认当前目录下的 `open-synergy.conf`；不存在时自动创建） |
| `--role server\|client` | 覆盖配置中的角色 |
| `--name <name>` | 本机屏幕名称 |
| `--port <n>` | 监听端口（主机）/ 主机端口（被控机） |
| `--server-host <ip>` | 主机地址（被控机角色） |
| `--listen-host <ip>` | 监听地址（主机角色，默认 `0.0.0.0`） |
| `--backend real\|null` | 输入后端（`null` 表示不捕获/不注入真实输入，用于测试） |
| `--no-clipboard` | 关闭剪贴板同步（文字/图片/文件） |
| `--client <name>=<x>,<y>,<w>,<h>@<ip>[:<port>]` | 在布局中添加或更新一台被控机 |
| `--demo` | 合成鼠标/键盘事件（null 后端集成演示） |
| `--install-service` / `--uninstall-service` / `--start-service` / `--stop-service` / `--restart-service` | 仅 Windows：管理锁屏后台服务（需管理员权限） |
| `--help` | 显示全部选项 |

`--backend real` 为默认值，使用真实捕获/注入。注意：GUI 始终保存到 `~/.open-synergy.conf`，而 CLI 默认使用 `./open-synergy.conf`；如需复用 GUI 配置，请传 `--config ~/.open-synergy.conf`。

## 配置文件

GUI 与 CLI 共用同一套 INI 风格格式。GUI 保存于 `~/.open-synergy.conf`（Windows 为 `%USERPROFILE%\.open-synergy.conf`）；CLI 使用 `--config` 指定的路径。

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

| 键 | 含义 |
| --- | --- |
| `role` | `server`（主机）或 `client`（被控机） |
| `name` | 本机屏幕名称；区分大小写，必须与主机控制机器列表中的名称一致 |
| `listen` | 主机监听地址（默认 `0.0.0.0`） |
| `port` | 主机监听端口 / 屏幕默认端口（默认 `24800`） |
| `serverHost`、`serverPort` | 被控机连接的主机地址与端口 |
| `backend` | `real`（默认）或 `null`（虚拟测试后端） |
| `clipboard` | `1` 开启剪贴板同步（默认），`0` 关闭 |
| `clipboardMaxMB` | 单次剪贴板同步上限（MB），默认 `100`，最大 `1024` |
| `[screen "<name>"]` | 单个屏幕矩形：`x`、`y`、`w`、`h`（虚拟桌面中的像素矩形）、`ip`（备注信息）、`port`，以及 `host=1`（唯一的主机屏幕）或 `host=0`（被控机） |

## 架构

```
src/core/       协议编解码（12 字节帧头）/ TCP 网络 / 布局几何 /
                配置 / 引擎 / HID 键码映射 / 剪贴板模型与同步
src/platform/   平台抽象接口：IScreenInfo / IInputInjector / IInputCapture / IClipboard
  macos/        CGEventTap 捕获、CGEvent 注入、权限检测、NSPasteboard
  windows/      WH_KEYBOARD_LL / WH_MOUSE_LL 钩子、SendInput、剪贴板、Windows 服务
src/app/        CLI、macOS AppKit GUI、Windows Win32 GUI、Info.plist
tests/          协议/布局/键码/配置单测 + 双引擎回环集成测试
cmake/          MinGW-w64 交叉编译工具链文件（Win7 i686、Win10/11 x86_64）
scripts/        构建与打包脚本
packaging/      NSIS 安装包脚本
.devcontainer/  用于 Windows 交叉编译的 Codespaces 环境
```

- 线协议以 USB HID 用法码为标准键码（macOS 虚拟键码与 Windows 扫描码互不兼容），两端各维护自己的映射表（`src/core/KeyMap.cpp`）。
- 鼠标使用被控机屏幕像素空间中的绝对坐标，不受两端鼠标加速设置影响。
- 引擎（`src/core/Engine.cpp`）是切换状态机的唯一持有者：主机以主屏原点计算虚拟桌面坐标；进入被控机后把本地光标停泊在屏幕中心，并用其位移增量推进被控机虚拟坐标，越界即切换。被控机只是无状态的注入端。

## 测试

```sh
cmake --build build && ./build/synergy-tests   # macOS
ctest --test-dir build                         # 通过 CTest 运行同样的测试
```

MSVC 构建请使用：`ctest --test-dir build-win -C Release --output-on-failure`。交叉编译产物中包含 `build-win-cross/synergy-tests.exe` 与 `build-win-cross-x64/synergy-tests.exe`。

覆盖范围：帧编解码（含分片喂入与坏数据）、布局相邻与越界判定、双平台 HID 映射、配置往返、server/client 双引擎回环（切换、按键转发、返回释放）、剪贴板序列化 / 分块重组 / 路径净化 / 文件落盘，以及双引擎剪贴板同步（切入下发、切回上传、不回环）。

## 已知限制

- 主机光标触到屏幕边缘像素即切换（操作系统把光标钳在屏幕内，无法感知「继续往外移」）。
- 不支持非美式键盘布局、死键及 IME 组合输入（按键以 HID 用法码 + 扫描码传输）。
- **Windows：** 普通前台模式下，系统会拒绝向 UAC 安全桌面、锁屏/登录界面及更高完整性进程（UIPI）注入输入。安装 `LocalSystem` 锁屏后台服务（见上文）后，即可在锁屏、登录界面及 UAC 弹窗下正常控制；`Ctrl+Alt+Del` 仍受限制。若捕获钩子失败或需要控制管理员权限窗口，请以管理员身份运行。
- **macOS：** 锁屏 / 登录窗口下不可控。
- 超过配置上限的剪贴板内容不会同步。
- 暂不支持多显示器主机。

## 安全说明

自 **0.1.0** 起，OpenSynergy 默认启用**零依赖端到端加密（Noise_XX：X25519 密钥交换 + ChaCha20-Poly1305 AEAD 认证加密 + SHA-256 持久化指纹）**，保护键鼠输入与剪贴板/文件传输免受局域网窃听与篡改。建议在共享网络环境中同时开启「PIN 配对 / 信任验证」模式，并通过设备指纹确认对方身份。调试排错时可通过配置 `encryption=0` 或 CLI `--no-encryption` 退回明文模式。

## 路线图

已在 0.1.0 完成：端到端加密与 PIN 配对、局域网自动发现与一键批准、多显示器与热分辨率同步、Ctrl↔Cmd 互换与单机调优、死角保护与边缘延迟、全局快捷键、系统托盘与开机自启、流式零内存放大剪贴板与按需拉取、跨机文件拖拽、Linux X11 后端、双语界面及 GitHub Actions CI。

后续探索方向：Wayland 原生 `libei` / XDG RemoteDesktop Portal 后端、Linux 原生 GUI、系统原生延迟渲染剪贴板集成（`WM_RENDERFORMAT` / `NSPasteboardItemDataProvider`）。

## 免责声明

OpenSynergy 是独立的开源项目，与 Symless Ltd 或 Synergy 项目无关，也未获其认可或授权；「Synergy」是 Symless Ltd 的商标。OpenSynergy 是受相同使用场景启发而从零实现的独立项目，使用自研线协议，无法与 Synergy、Barrier 或 Deskflow 互通。

## 许可证

OpenSynergy 以 **GNU 通用公共许可证第 3 版（GPL-3.0）** 授权。完整许可证文本见 [LICENSE](LICENSE)。

Copyright (C) 2026 dtcjf.
