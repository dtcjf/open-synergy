<p align="center">
  <img src="packaging/assets/OpenSynergy-logo.png" width="128" height="128" alt="OpenSynergy Logo">
</p>

# OpenSynergy

[English](README.md) | [简体中文](README.zh-CN.md)

[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)

OpenSynergy 是一款轻量级、开源的局域网键鼠共享工具（软件 KVM）。把一套物理键盘鼠标接在主机上，即可用它控制多台 macOS、Windows 与 Linux 电脑：光标移动到共享屏幕边缘时，焦点自动切换到相邻电脑。

本项目是采用 C++17 从零实现的独立项目，复刻 Synergy 风格的核心功能集，不依赖第三方库。当前版本：**0.0.6**。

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

- **键鼠共享与扩展设备支持** —— 转发鼠标移动、左/右/中键及**侧键（Mouse 4/5 前进后退）**、拖拽、**高精度平滑滚轮（修正 macOS ↔ Windows 水平滚轮方向）**，以及全键盘、**F13–F24、菜单键、多媒体键（音量/静音/播放暂停/切歌）与 Unicode 字符回退**。
- **跨平台效率增强与全局快捷键** —— 支持按被控机独立配置 **Ctrl ↔ Cmd 互换（macOS ↔ Windows 无缝复制粘贴）**、垂直/水平滚轮翻转、指针速度倍率（`0.25x`–`4.0x`）；提供**死角保护（Dead Corners）**、**边缘切换延迟**、**按住 Alt/Ctrl 切屏**、**双击边缘切屏**，以及主机全局快捷键（`Ctrl+Alt+Esc` 紧急回主机、`Ctrl+Alt+1..9` / 方向键直切屏幕）。
- **端到端加密与多网卡零配置局域网发现** —— 内置零依赖 **OSE2（Noise_XX + CPace-X25519 PAKE + ChaCha20-Poly1305 + SHA-256/HKDF）端到端加密**，支持客户端 256 位 TOFU 服务端公钥钉扎、**6 位 PIN 配对 / 信任列表（带按 IP 防爆破限流）**及主机端**新设备指纹校验一键批准**；支持按每张网卡独立绑定套接字（`IP_BOUND_IF` / `IP_UNICAST_IF` / `SO_BINDTODEVICE`）的 **多网卡 UDP 局域网自动发现**、同网段回包亲和及多网卡 / DHCP 变化自动故障切换。
- **全平台深度多网卡适配与兼容** —— 跨平台结构化网卡发现与智能优先级排序（有线以太网 > Wi-Fi > 雷雳/系统网桥 > 直连链路本地 `169.254/16` > VPN > 虚拟网卡，默认过滤代理 Fake-IP TUN），覆盖 macOS（`SystemConfiguration`）、Windows 7 SP1+（`GetAdaptersAddresses` 网关与跃点数）与 Linux（`sysfs` + `/proc/net/route`）；支持 Happy-Eyeballs 并行多地址 TCP 建连（`connectToAny`）及逗号分隔的多主机备用 IP；支持主机/被控机按需严格绑定指定网卡（`networkInterface` / `--interface`，含物理、直连网线、VPN 与虚拟网卡）；概览页提供全量网卡/IP 下拉选择、单网卡一键复制与热插拔自动刷新。
- **流式零内存放大剪贴板与跨机文件拖拽** —— 文本、图片（支持图文共存）及大文件直接从磁盘流式分块传输（峰值内存仅约 2 MB，32 位 Windows 7 也可稳定传输数百 MB 文件）；支持按类型过滤、传输进度与取消、可选**按需延迟拉取（Lazy）**模式，以及**跨机文件拖拽**。
- **多显示器与视觉辅助** —— 支持 macOS / Windows（`MOUSEEVENTF_VIRTUALDESK`）/ Linux（XRandR）多显示器虚拟桌面与热插拔分辨率实时同步、切入自动唤醒黑屏、切屏光环视觉提示，以及崩溃安全的 Windows 主机光标隐藏。
- **跨平台统一现代桌面工作台、托盘与双语界面** —— macOS（原生 AppKit 浅/深色自适应与 SF Symbols）与 Windows（现代扁平白卡片、双缓冲侧边栏、分段标签与高亮主操作按钮）采用完全统一的单窗口侧边栏架构（**概览** / **屏幕与设备** / **偏好设置** / **运行日志** / **帮助与关于**），配备常驻顶部操作栏（**保存配置** + 未保存状态提示 + **启动/停止共享**）、统一「**服务 / 视图 / 工具 / 帮助**」菜单栏与快捷键（`Cmd/Ctrl+1..5`、`Cmd/Ctrl+R`、`Cmd/Ctrl+S`）、状态栏/系统托盘常驻、关闭隐藏到托盘、开机自启、中英双语（`zh-CN` / `en-US`）实时切换及分级日志导出。
- **Windows 锁屏与 UAC 服务** —— 默认启用的安全加固 `LocalSystem` 后台服务（`windowsService=1`，附加 `TokenUIAccess=1`、主界面实时连接状态与日志流显示、取消 UAC 可降级前台模式），支持 `Win+L` 锁屏、登录界面及 UAC 弹窗下持续控制，自动将服务二进制与身份密钥隔离至仅 SYSTEM/管理员可写的 `%ProgramData%\OpenSynergy\` 目录，并通过活动用户令牌模拟将剪贴板/拖拽文件写入当前用户私有 `%LOCALAPPDATA%\Temp`。
- **跨平台支持** —— 支持 macOS（Apple Silicon 及 Universal `arm64+x86_64`）、Windows 7 SP1 x86、Windows 10/11 x64 与 Linux（X11/XTest/XRandR/XFixes CLI）。

## 支持的平台

| 平台 | 架构 | 说明 |
| --- | --- | --- |
| macOS 11+ | arm64 / Universal (`arm64+x86_64`) | 原生 `.app`（含菜单栏常驻与 `.icns` 图标）；`CGEventTap` 捕获、`CGEvent` 注入、多显示器支持；需要「辅助功能」权限 |
| Windows 7 SP1 | 32 位 (x86) | 低级钩子（`WH_KEYBOARD_LL` / `WH_MOUSE_LL`）捕获、`SendInput`（含 `MOUSEEVENTF_VIRTUALDESK` 多屏）注入；静态 CRT，含 ComCtl32 v6 清单与系统托盘 |
| Windows 10 / 11 | 64 位 (x64) | 同一套代码；UCRT 随系统自带 |
| Linux | x86_64 / arm64 | X11（`XTest` / `XRandR` / `XFixes`）CLI 后端，采用事件驱动 `XFixes` 剪贴板监听（经安全 `xclip` 支持 `TARGETS` 文本/PNG/BMP/文件；无 X11 开发库时自动回退为 `null` 测试后端） |

macOS、Windows 与 Linux（X11 CLI）均支持主机和被控机两种角色。

## 从源码构建

环境要求：CMake 3.20+、C++17 编译器及目标平台 SDK。

CMake 选项：

| 选项 | 默认值 | 说明 |
| --- | --- | --- |
| `OPEN_SYNC_BUILD_GUI` | `ON` | 构建原生 GUI 程序（macOS AppKit / Windows Win32） |
| `OPEN_SYNC_BUILD_TESTS` | `ON` | 构建 `synergy-tests` 单元与集成测试程序 |
| `OPEN_SYNC_MACOS_UNIVERSAL` | `OFF` | 构建 macOS 通用二进制（`arm64` + `x86_64`） |

### macOS（Apple Silicon / Universal）

需要 Xcode Command Line Tools（`xcode-select --install`）。

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/synergy-tests        # 单元 + 加密向量 + 回环集成测试
open build/OpenSynergy.app
```

如需构建通用二进制（`arm64` + `x86_64`），请传入 `-DOPEN_SYNC_MACOS_UNIVERSAL=ON`。

构建产物：`build/OpenSynergy.app`（GUI）、`build/open-synergy-cli`（CLI）和 `build/synergy-tests`。

生成签名发布包与压缩包：

```sh
./scripts/package-macos.sh              # dist/OpenSynergy-0.0.6-macOS-<arch>.zip
UNIVERSAL=1 ./scripts/package-macos.sh  # dist/OpenSynergy-0.0.6-macOS-universal.zip
```

脚本会执行构建与测试、对 `OpenSynergy.app` 做 ad-hoc 签名并复制到 `dist/OpenSynergy.app`；支持通过 `VERSION=<version>` 覆盖版本号（默认 `0.0.6`）。

### Linux（X11 CLI）

需要 CMake、g++（或 clang++）及 X11 开发库（推荐同时安装 `xclip` 以支持剪贴板同步）：

```sh
sudo apt-get install -y cmake g++ libx11-dev libxtst-dev libxrandr-dev libxfixes-dev xclip
cmake -S . -B build-linux -DCMAKE_BUILD_TYPE=Release
cmake --build build-linux -j
ctest --test-dir build-linux --output-on-failure
```

构建产物：`build-linux/open-synergy-cli` 与 `build-linux/synergy-tests`。若未安装 X11 开发头文件，CMake 会自动回退为无头 `null` 测试后端。

### Windows 7 SP1 x86（MSVC 本机构建）

需要 **Visual Studio 2019 (v142)** 及「使用 C++ 的桌面开发」工作负载，以及 CMake 3.20+。VS2022 已放弃 Windows 7 目标，不能用于此构建。在 PowerShell 中运行：

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-windows.ps1
```

脚本以 `-A Win32`、静态 CRT（`/MT`）配置，构建到 `build-win/` 并运行测试（`ctest`）。x86 可执行文件（`OpenSynergy.exe`、`open-synergy-cli.exe`）以静态 CRT 构建到 `build-win/`，因此在干净的 Windows 7 SP1 机器上无需安装 VC++ 运行库即可运行。发布前请务必在真实 Windows 7 SP1 机器上实测生成的二进制。

### 交叉编译 Windows 安装包（MinGW-w64 + NSIS）

在 Linux（Debian/Ubuntu、GitHub Actions 或 GitHub Codespaces）或 macOS 上，使用 MinGW-w64 与 NSIS 即可交叉编译 Windows 安装包与便携版压缩包。推荐用这种方式生成发布包。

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

- **`build-windows-cross.sh`（Win7 x86）** 使用 `cmake/mingw-i686-win7.cmake` 配置（`_WIN32_WINNT=0x0601`、子系统版本 6.1、静态链接 `libgcc`/`libstdc++`/`libwinpthread`、使用系统 `msvcrt.dll` CRT）。打包前会审计 PE 头：x86 机器类型、子系统版本 6.1、无 `api-ms-win-*` / VC++ / libstdc++ / libwinpthread 导入。（注：macOS Homebrew `mingw-w64` 固定链接 UCRT，正式 Win7 SP1 安装包请在 Debian/Ubuntu CI 或 Visual Studio 2019 下构建。）产物：
  - `dist/OpenSynergy-0.0.6-win7-x86-setup.exe` —— NSIS MUI2 安装包（管理员安装、开始菜单及可选桌面快捷方式、可选放行 Windows 防火墙 TCP 24800 / UDP 24801、卸载项）
  - `dist/OpenSynergy-0.0.6-win32-portable.zip` —— 免安装版
- **`build-windows-cross-x64.sh`（Win10/11 x64）** 使用 `cmake/mingw-x86_64-win10.cmake` 配置，静态链接 `libgcc`/`libstdc++`/`libwinpthread`，子系统版本 6.1。PE 审计：x86_64、子系统 6.1、无 `VCRUNTIME` / `MSVCP` / libstdc++ / libwinpthread 导入（允许 UCRT `api-ms-win-crt-*` 导入，Windows 10/11 自带）。产物：
  - `dist/OpenSynergy-0.0.6-win10-x64-setup.exe` —— NSIS MUI2 安装包（安装到 `Program Files\OpenSynergy`，使用 64 位注册表视图；检测到旧的 32 位 Win7 版会先静默卸载）
  - `dist/OpenSynergy-0.0.6-win64-portable.zip` —— 免安装版
- 两个脚本都支持 `VERSION=<version>`（默认 `0.0.6`）与 `SKIP_PACKAGE=1`（跳过 NSIS/zip 打包），并打印安装包的 SHA-256 校验值。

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

1. 解压 `OpenSynergy-<version>-macOS-universal.zip`（同时兼容 Apple Silicon 与 Intel Mac）或 `OpenSynergy-<version>-macOS-arm64.zip`，将 `OpenSynergy.app` 拖入 `/Applications`。
2. 该应用包为 ad-hoc 签名、未经公证。若首次启动被 Gatekeeper 拦截，请右键应用选择「打开」，或在「系统设置 → 隐私与安全性」中允许打开。
3. 授予「辅助功能」权限（参见[快速上手](#快速上手gui)）。

### Windows

- **安装包：** 以管理员身份运行 `OpenSynergy-<version>-win7-x86-setup.exe`（Windows 7）或 `OpenSynergy-<version>-win10-x64-setup.exe`（Windows 10/11）。Modern UI 2 安装包会安装到 `Program Files`、创建开始菜单（及可选桌面）快捷方式、支持一键添加 Windows 防火墙规则（TCP 24800 / UDP 24801），并写入「应用和功能」卸载项。x64 安装包会自动卸载已有的 32 位 Win7 版本。卸载时会自动停止并移除锁屏后台服务及防火墙规则。
- **免安装版：** 解压 `OpenSynergy-<version>-win32-portable.zip` 或 `OpenSynergy-<version>-win64-portable.zip`，直接运行 `OpenSynergy.exe`（同目录下包含 CLI `open-synergy-cli.exe`）。

### Linux

从源码构建 `open-synergy-cli`（见 [Linux（X11 CLI）](#linuxx11-cli)），如需 X11 剪贴板同步请安装 `xclip`。

## 使用

### 快速上手（GUI）

OpenSynergy 在 macOS 与 Windows 上均采用**跨平台统一的单窗口工具台布局**：左侧导航栏一键切换 **概览**（`Cmd/Ctrl+1`）、**屏幕与设备**（`Cmd/Ctrl+2`）、**偏好设置**（`Cmd/Ctrl+3`）、**运行日志**（`Cmd/Ctrl+4`）和 **帮助与关于**（`Cmd/Ctrl+5`），右上角常驻「**保存配置**」与「**启动 / 停止共享**」主操作栏，菜单栏统一组织为「**服务 / 视图 / 工具 / 帮助**」。

GUI 现已支持**中英双语（`zh-CN` / `en-US`）**：默认自动跟随系统语言，可在「**概览 → 快捷控制**」、「**偏好设置 → 常规与系统**」、顶部菜单「**视图 → 界面语言 / Language**」或**状态栏/系统托盘**菜单中随时切换，全部页面与菜单即时生效并自动保存（无需重启）。

首次运行前：

- **macOS（主机与被控机都需要）：** OpenSynergy 捕获与注入输入都需要「辅助功能」权限。请打开「系统设置 → 隐私与安全性 → 辅助功能」，启用 **OpenSynergy**，然后完全退出并重启应用。未授权时顶部会自动显示权限提示横幅及「请求授权」「打开系统设置」按钮；在「偏好设置 → 常规与系统」与「服务」菜单中也可随时操作。重新编译或升级覆盖 `.app` 后，请先从辅助功能列表中移除再重新勾选。
- **Windows：** 在 Windows 防火墙中放行 OpenSynergy —— 入站 TCP `24800`（数据通信）与 UDP `24801`（局域网自动发现，可选；NSIS 安装包支持勾选自动添加）。若捕获钩子启动失败，或需要控制高权限/管理员窗口，请以管理员身份运行 OpenSynergy（或保持默认启用的锁屏后台服务）。

配置主机：

1. 两台电脑都启动 OpenSynergy。在「**概览**」页的「**本机 IP**」下拉框中可直接查看全部已检测网卡的名称与 IP（支持热插拔自动刷新、一键**复制**当前所选网卡 IP 及**刷新**）以及持久化**端到端加密指纹**。如需将主机监听/局域网发现或被控机出站流量固定在指定网卡（支持有线以太网、Wi-Fi、直连网线、VPN 或虚拟网卡），可在「**偏好设置 → 安全与高级**」中选择「**绑定网卡**」（默认「**自动 · 所有物理网卡**」）。
2. 主机端（「**概览**」页）：在角色切换器中选择「**主机 (Server)**」，填写**本机名称**（如 `MacPC`）与端口 `24800`（默认），按需在「**偏好设置**」中调整剪贴板、切屏与安全参数后，点击右上角「**保存配置**」（`Cmd/Ctrl+S`）。
3. 主机端：点击右上角「**启动共享**」（`Cmd/Ctrl+R`），或通过菜单「服务 → 启动共享」启动。
4. 在一体化「**屏幕与设备**」页（`Cmd/Ctrl+2`）添加并排列被控机：
   - **一键批准（推荐）：** 直接在被控机端连接主机，主机顶部会弹出新设备请求横幅（显示名称、IP、分辨率与指纹），点击「**允许并加入**」即可自动添加并加入信任列表。
   - **手动添加：** 在下方「受控设备管理」输入被控机名称（须与被控机端的本机名称完全一致，区分大小写）和可选备注/IP，点击「**添加 / 更新**」。
   - **可视化排列与单机调优（实时生效）：** 直接在上方画布中拖动屏幕块贴合主机边缘（松手自动磁吸对齐，不会重叠），或选中被控机点击「**← 左 / → 右 / ↑ 上 / ↓ 下**」一键贴边；在下方选中任意被控机即可实时切换 **Ctrl ↔ Cmd 互换**、**滚轮反转**与**指针倍率**。亮绿色粗边表示可穿越边界；主机屏幕块标有 `★`。

配置被控机：

5. 被控机端（「**概览**」页）：在角色切换器中选择「**被控机 (Client)**」，在「**局域网发现**」栏点击「**扫描**」选择在线主机后点「**填入**」（优先展示同网段有线主机），或手动填写主机局域网 IP（支持逗号分隔的多网卡备用 IP，例如 `10.0.0.1, 192.168.1.20`）；若主机开启了 PIN 配对，可在「偏好设置 → 安全与高级」中填入 6 位 PIN。点击「**保存配置**」与「**启动共享**」。
   - 开启自动发现时，多网卡切换或主机 DHCP 更换 IP 后被控机会自动并发探测同指纹主机的可达地址并平滑切回；网络断开后按指数退避自动重连。
   - 握手成功后会自动上报多显示器真实几何信息，分辨率或显示器热插拔时自动同步主机画布。

使用：

6. 把主机光标推向亮绿色边缘即可切入被控机；把光标从被控机推回对应边缘即可返回主机。控制被控机期间，主机光标停泊在主机屏幕中心并隐藏（Windows 端使用崩溃安全的分层遮罩窗口隐藏光标）。

### 全局快捷键与效率选项

主机端默认开启全局快捷键（`hotkeys=1`）：

| 快捷键 | 功能 |
| --- | --- |
| `Ctrl+Alt+Esc` | 紧急返回主机并释放所有已按下按键 |
| `Ctrl+Alt+1` … `Ctrl+Alt+9` | 直接切换到第 1 台（主机）或第 2…9 台被控机 |
| `Ctrl+Alt+方向键` | 直接切换到指定方向的相邻屏幕 |

更多实用控制（在「屏幕与设备」与「偏好设置 → 输入与剪贴板」中设置）：

- **单机独立调优：** `Ctrl ↔ Cmd` 互换（macOS ↔ Windows 无缝快捷键）、垂直/水平滚轮反转、指针速度倍率（`0.25x`–`4.0x`）。
- **防误触切屏：** 死角保护（`deadCornerPx`，默认 `32` 像素）、边缘停留延迟（`switchDelayMs`）、需按住 Alt/Ctrl 切屏（`switchRequireMod`）、双击边缘切屏（`doubleTapEdge`）。
- **托盘与常驻体验：** 关闭最小化到菜单栏/系统托盘、登录开机自启、启动软件自动开始共享、切入唤醒远程黑屏、切屏光环视觉提示，以及带时间戳与级别过滤的日志导出。

### 剪贴板同步与跨机文件拖拽

在**两端**都启用「同步剪贴板」（「概览 → 快捷控制」、「偏好设置 → 输入与剪贴板」、菜单「工具 → 同步剪贴板 (实时生效)」，或配置文件中的 `clipboard=1`）。该功能默认开启。

- **流式零内存放大：** 文本、图片（PNG；Windows 侧写入 `CF_DIB` + PNG，且支持图文共存）以及文件和文件夹直接从磁盘流式分块传输（峰值内存约 2 MB，32 位 Windows 7 也可稳定传输数百 MB 大文件）。
- **按类型过滤与传输控制：** 可分别开关文字（`clipSyncText`）、图片（`clipSyncImage`）和文件（`clipSyncFiles`）；支持查看实时传输进度并随时取消。
- **可选按需延迟拉取（Lazy）：** 开启 `clipLazy=1` 后，超过 `clipLazyThresholdKB`（默认 `512` KB）的内容会先通告元数据，按需触发后再拉取。
- **接收文件落盘：** 写入当前用户私有目录（macOS/Linux 为 `$XDG_RUNTIME_DIR` 或 `~/.cache/OpenSynergy-Clipboard/` 且权限 `0700`；Windows 含 `LocalSystem` 锁屏服务模式均通过活动用户令牌写入该用户私有的 `%LOCALAPPDATA%\Temp\OpenSynergy-Clipboard`，仅保留最近两次），随后以文件形式放入剪贴板，直接「粘贴」即可。
- **跨机文件拖拽（`dragDrop=1`）：** 按住鼠标左键将文件拖过亮绿色共享边缘，即可直接流式传输到目标机。
- **大小上限：** 单次上限默认 100 MB（`clipboardMaxMB`，最大 `1024`）。剪贴板与拖拽采用有界低优先级分块，不影响键鼠低延迟。
- macOS 读取「桌面/文稿/下载」中的文件时，系统可能弹出文件访问授权，请允许。

### Windows 锁屏 / UAC 支持（后台服务）

Windows 将锁屏、开机登录界面与 UAC 弹窗隔离在 `WinSta0\Winlogon` 安全桌面中，普通进程（即便是管理员）无法向其注入键鼠事件。如需在锁屏状态下继续控制 Windows 电脑：

1. 在 Windows 端打开 OpenSynergy，配置好角色、名称、端口、安全选项与主机 IP，点击「保存配置」。
2. Windows 端默认勾选「**启动共享时默认使用锁屏/UAC 后台服务**」（`windowsService=1`，可在「偏好设置 → 常规与系统」切换，并在「概览 → 快捷控制」实时查看/启停），直接点击右上角「**启动共享**」或菜单「**服务 → 启用锁屏后台服务**」并在 UAC 弹窗中点击「是」即可（取消授权时可选择降级为普通前台模式）。
   - 安装的 Windows 服务名为 `OpenSynergy`（`LocalSystem`、开机自启）。
   - 服务运行在 Session 0，会自动将工作进程 `open-synergy-cli.exe --service-worker` 以 `SYSTEM`（并附加 `TokenUIAccess=1`）身份启动到当前活跃交互会话（`WTSGetActiveConsoleSessionId`）。
   - 输入捕获与注入线程通过 `OpenInputDesktop` + `SetThreadDesktop` 自动跟随 `Default` ↔ `Winlogon` 桌面切换，主界面实时显示服务的连接状态与运行日志；锁屏桌面会跳过剪贴板同步以防泄露，登录后剪贴板工作线程会自动重新附着到活跃的 `Default` 桌面。
   - 服务二进制（`open-synergy-cli.exe`）、配置文件（`open-synergy.conf`）与身份私钥（`identity.key`）会自动隔离复制到仅 `SYSTEM`/`Administrators` 可写 ACL 的 `%ProgramData%\OpenSynergy\` 目录（拒绝符号链接/重解析点），运行日志写入 `%ProgramData%\OpenSynergy\service.log`。
   - 服务模式下收到的剪贴板与拖拽文件通过 `WTSQueryUserToken` 模拟写入当前登录用户的私有 `%LOCALAPPDATA%\Temp`，不再使用公共目录 `C:\Users\Public`。
3. 修改配置并点击「保存配置」后，若检测到服务正在运行，OpenSynergy 会提示立即重启服务以应用新配置（也可在「服务」菜单中手动停止并重新启动服务）。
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

`open-synergy-cli` 是无界面可执行文件（macOS 为 `build/open-synergy-cli`，Linux 为 `build-linux/open-synergy-cli`，Windows 为 `open-synergy-cli.exe`），适合 Linux X11 环境、脚本调用、调试以及免权限测试。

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
| `--server-host <ip>` | 主机地址（被控机角色；支持逗号分隔的多网卡备用 IP，如 `10.0.0.1,192.168.1.20`） |
| `--listen-host <ip>` | 监听地址（主机角色，默认 `0.0.0.0`） |
| `--interface <nic\|ip>` | 将主机监听/发现或被控机出站流量绑定到指定网卡 ID、显示名称或 IPv4（`auto` 表示自动使用所有物理网卡） |
| `--list-interfaces` | 列出所有检测到的 IPv4 网卡及类型、网段、广播地址、网关、跃点数与优先级评分后退出 |
| `--backend real\|null` | 输入后端（`null` 表示不捕获/不注入真实输入，用于测试） |
| `--no-clipboard` | 关闭剪贴板同步（文字/图片/文件） |
| `--no-encryption` | 关闭 OSE2/Noise_XX 端到端加密（明文调试模式） |
| `--require-pairing` | 启用 PIN 配对或信任指纹验证 |
| `--pin <6-digits>` | 配对 PIN（主机期望 PIN / 客户端连接 PIN） |
| `--no-discovery` | 关闭 UDP 局域网自动发现 |
| `--dead-corner <px>` | 屏幕四角防误触死区像素（默认 `32`） |
| `--switch-delay <ms>` | 边缘停留切屏延迟（毫秒） |
| `--language auto\|zh\|en` | 写入配置文件的界面语言偏好（`auto`、`zh` 或 `en`） |
| `--client <name>=<x>,<y>,<w>,<h>@<ip>[:<port>]` | 在布局中添加或更新一台被控机 |
| `--demo` | 合成鼠标/键盘事件（null 后端集成演示） |
| `--install-service` / `--uninstall-service` / `--start-service` / `--stop-service` / `--restart-service` | 仅 Windows：管理锁屏后台服务（需管理员权限） |
| `--help` | 显示全部选项 |

`--backend real` 为默认值，使用真实捕获/注入。注意：GUI 始终保存到 `~/.open-synergy.conf`，而 CLI 默认使用 `./open-synergy.conf`；如需复用 GUI 配置，请传 `--config ~/.open-synergy.conf`。

## 配置文件

GUI 与 CLI 共用同一套 UTF-8 原子保存的 INI 配置文件。GUI 保存于 `~/.open-synergy.conf`（Windows 为 `%USERPROFILE%\.open-synergy.conf`），持久化 X25519 身份密钥默认保存在同目录的 `.open-synergy.key`。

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

| 键 | 含义 |
| --- | --- |
| `role`、`name` | `server`（主机）或 `client`（被控机）；区分大小写的屏幕名 |
| `listen`、`networkInterface`、`port` | 主机监听地址（`0.0.0.0`）、可选绑定网卡（空/`auto` 表示自动使用所有物理网卡；也可填稳定网卡 ID/GUID、显示名或 IPv4，主机与被控机通用）与 TCP 端口（默认 `24800`） |
| `serverHost`、`serverPort` | 被控机连接的主机地址（支持多网卡逗号分隔备用 IP）与端口 |
| `backend` | `real`（默认）或 `null`（虚拟测试后端） |
| `clipboard`、`clipboardMaxMB` | 剪贴板同步总开关（默认 `1`）及单次上限（MB，默认 `100`，最大 `1024`） |
| `clipSyncText`、`clipSyncImage`、`clipSyncFiles` | 剪贴板按类型过滤开关（均默认 `1`） |
| `clipLazy`、`clipLazyThresholdKB` | 按需延迟拉取开关（默认 `0`）及阈值（KB，`16`–`65536`，默认 `512`） |
| `deadCornerPx`、`switchDelayMs`、`switchRequireMod`、`doubleTapEdge` | 防误触切屏设置（死角 `0`–`300` px、停留 `0`–`2000` ms、需按 Alt/Ctrl、双击边缘） |
| `hotkeys` | 主机全局快捷键开关（默认 `1`） |
| `autoStartSharing`、`launchAtLogin`、`closeToTray` | 启动自动共享、登录开机自启、关闭最小化到托盘 |
| `wakeOnEnter`、`visualSwitchCue`、`dragDrop` | 切入自动唤醒、切屏光环提示、跨机文件拖拽 |
| `windowsService` | 仅 Windows：点击「启动共享」时默认以 `LocalSystem` 锁屏/UAC 后台服务运行（默认 `1`） |
| `language` | 界面语言：`auto`（默认）、`zh` 或 `en` |
| `encryption`、`requirePairing`、`pairingPin`、`identityKeyPath` | Noise_XX 端到端加密（默认 `1`）、配对模式、6 位 PIN、自定义身份密钥路径 |
| `discovery`、`discoveryPort` | UDP 局域网自动发现开关（默认 `1`）及端口（默认 `24801`） |
| `[screen "<name>"]` | 屏幕矩形（`x`、`y`、`w`、`h`、`ip`、`port`、`host=1\|0`）及单机项 `swapCmdCtrl`、`invertScrollV`、`invertScrollH`、`mouseScale`（`0.25`–`4.0`） |
| `[trusted]` | 引号转义的 TOFU 256 位 SHA-256 公钥哈希表（`"<对端名称>"=<64位十六进制>`，向下兼容读取旧版短指纹） |

## 架构

```
src/core/         协议编解码（12 字节帧头 + 流式 OSCB）/ Noise_XX 加密
                  （X25519 + ChaCha20-Poly1305 + SHA-256/HKDF）/ UDP 局域网发现 /
                  TCP 网络 / 布局几何 / 配置 / 引擎 / HID 键码映射 /
                  流式剪贴板与跨机拖拽 / 分级日志
src/platform/     平台抽象接口：IScreenInfo / IInputInjector / IInputCapture / IClipboard
  macos/          CGEventTap 捕获、CGEvent 注入、多显示器、权限检测、NSPasteboard
  windows/        WH_KEYBOARD_LL / WH_MOUSE_LL 钩子、SendInput（VIRTUALDESK）、遮罩隐藏光标、
                  剪贴板、LocalSystem 锁屏后台服务
  linux/          X11 / XTest / XRandR / XFixes 捕获与注入、xclip 剪贴板（无头 Null 回退）
src/app/          CLI、共享 GuiModel 与双语 I18n、macOS AppKit GUI、Windows Win32 GUI、Info.plist
tests/            协议、RFC 加密向量、局域网发现、布局、键码、配置、GUI 模型，以及
                  双引擎加密回环 / 流式剪贴板 / 跨机拖拽集成测试
cmake/            MinGW-w64 交叉编译工具链文件（Win7 i686、Win10/11 x86_64）
scripts/          macOS 打包、MSVC 本机构建与 MinGW-w64 Windows 交叉构建脚本
packaging/        NSIS MUI2 安装包、Windows VERSIONINFO 资源、ComCtl32 v6 清单与图标资产
.github/workflows GitHub Actions 跨平台 CI（macOS Universal、Linux X11、Windows x86/x64）
.devcontainer/    用于 Windows 交叉编译的 Codespaces 环境
```

- **统一键码映射：** 线协议以 USB HID 用法码为标准键码（`src/core/KeyMap.cpp`），并配合 Unicode 码点回退（`KeyUnicode`），让 macOS 虚拟键码、Windows 扫描码与 Linux X11 KeySym 准确互译。
- **虚拟桌面坐标：** 鼠标使用目标屏幕虚拟桌面空间（覆盖该机全部显示器）中的绝对像素坐标，不受两端鼠标加速设置影响。
- **加密传输层（`OSE2`）：** TCP 建立后执行 Noise_XX + CPace-X25519 PAKE 认证握手（X25519 + Elligator2 + ChaCha20-Poly1305 + SHA-256/HKDF），客户端在发送 Msg 3 前验证已钉扎的 256 位服务端公钥哈希，服务端在返回前校验基于 `(se, ss)` 的客户端私钥持有权确认标签，后续帧全部经单调 64 位 nonce 的 AEAD 分组加密传输。
- **单状态机引擎：** `Engine`（`src/core/Engine.cpp`）唯一持有切换状态机、全局快捷键、多屏几何热更新及流式剪贴板/拖拽工作线程（`src/core/EngineClipboard.cpp`）；被控机为无状态注入端。

## 测试

```sh
cmake --build build && ./build/synergy-tests   # macOS
ctest --test-dir build --output-on-failure     # 通过 CTest 运行同样的测试
```

Linux：`ctest --test-dir build-linux --output-on-failure`。MSVC：`ctest --test-dir build-win -C Release --output-on-failure`。交叉编译产物同样包含 `build-win-cross/synergy-tests.exe` 与 `build-win-cross-x64/synergy-tests.exe`。

测试套件覆盖（`tests/test_main.cpp`，已在 Debug ASan+UBSan、ThreadSanitizer 及 Release 下全量验证）：

- 帧编解码与增量 `FrameParser`（分片喂入、缓冲上限、UTF-8 码点安全截断、坏数据拒收）
- 密码学 RFC 标准测试向量（FIPS 180-4 SHA-256、RFC 2104 HMAC-SHA256、RFC 5869 HKDF、RFC 7748 X25519、RFC 8439 ChaCha20-Poly1305）、Elligator2 CPace-X25519 交换律、`0600` 私钥持久化与 `"OSE2"` 实时握手安全测试（PIN 验证、MITM 公钥错配拦截、伪造 Msg 3 拒收）
- UDP 局域网发现广播帧校验与并发启停/探测测试
- 多邻居同侧按光标坐标穿越、L 型屏幕子图缩放平移、多机磁吸与防重叠
- 跨平台 HID、Windows NumLock 扩展扫描码与 Linux X11 level-0 小键盘键码映射
- UTF-8 原子配置往返、INI 注入防御、UTF-8 BOM、未知段隔离及 `NaN`/`Inf` 容错
- 双引擎加密回环集成与 TSan 高并发压力测试（跨屏切换、死角保护、主机修饰键连发不卡键、全局快捷键、Ctrl↔Cmd 互换、滚轮反转、客户端服务端公钥 TOFU 钉扎、指纹校验一键批准）
- 流式剪贴板（`OSCB`）安全与 I/O（32 位溢出与 OOM DoS 防御、分片序号校验、严格哈希校验、文件读错中止不填零、半成品目录清理、快速复制切回不丢、空手不误触发拖拽、按需延迟拉取与跨机拖拽）
- 共享 `GuiModel` 统一导航架构、双语状态格式化器、画布计算、锚点拖拽会话 `LayoutDragSession` 回归测试（120Hz 微步长跨侧脱磁吸、边缘平滑滑动、点击防抖、取消回滚与最小可视命中）、双语 `I18n` 与并发 `Logger::setSink(nullptr)` 无 UAF 回归测试
- 多网卡适配与兼容测试套件：网卡优先级评分排序（有线以太网 > Wi-Fi > 网桥 > 直连链路本地 > 虚拟网卡 > VPN > 代理 Fake-IP TUN）、稳定 ID/GUID/IP/显示名解析、CIDR 子网匹配与亲和度排序、多主机地址拆分、`networkInterface` 配置持久化、向下兼容多 IP UDP 广播帧编解码、Happy-Eyeballs 并行多地址建连（绕过黑洞 IP + 指定出站网卡绑定）、主机指定网卡严格隔离（禁止静默回退 `0.0.0.0`）、多主机加密故障转移及 `GuiModel` 网卡展示格式化
- 非阻塞 TCP 连接与握手途中取消响应速度

## 已知限制

- **键盘布局与输入法：** 按键以 USB HID 用法码 + Unicode 码点回退传输，常规非 ASCII 字符可正常输入，但跨机实时 IME 候选/预编辑状态暂不同步。
- **Windows：** 点击「启动共享」默认以 `LocalSystem` 锁屏后台服务运行（`windowsService=1`），可在锁屏、登录界面及 UAC 弹窗下正常控制（`Ctrl+Alt+Del` 仍受 Windows 安全策略限制）；若切换为普通前台模式，系统会拒绝向 UAC 安全桌面、锁屏/登录界面及更高完整性进程（UIPI）注入输入。
- **macOS：** 锁屏 / 登录窗口下不可控。发布包为 ad-hoc 签名、未经 Apple 公证（首次启动请右键 →「打开」）。
- **Linux：** 当前仅提供 CLI 与 X11（`XTest`/`XRandR`/`XFixes`）后端；Wayland 会话需依赖 XWayland，原生 `libei` / XDG RemoteDesktop Portal 位于后续路线图。
- **剪贴板大小：** 超过 `clipboardMaxMB`（默认 100 MB、上限 1024 MB）的内容不会同步。

## 安全说明

自 **0.0.3** 起，OpenSynergy 默认启用加固的 **`OSE2`** 端到端加密传输（**Noise_XX + CPace-X25519 PAKE + ChaCha20-Poly1305 AEAD + 客户端 256 位 SHA-256 TOFU 服务端公钥钉扎**），保护键鼠输入与剪贴板/文件传输免受局域网窃听、篡改与主动中间人攻击：

- **升级提示：** `OSE2` 取代了 v0.0.2 的旧版 `OSE1` 握手，彻底阻断主动 MITM 对 6 位 PIN 的离线暴力枚举并强化客户端私钥持有权校验。加密模式下请确保主机与被控机同步升级至 **0.0.3 及以上版本**（调试排错时仍可通过 `encryption=0` 或 `--no-encryption` 退回明文模式）。
- **配对与防爆破：** 建议在共享网络中开启「PIN 配对 / 信任验证」（`requirePairing=1` / `--require-pairing`），配合主机端按 IP 认证限流与指纹确认一键批准。
- **系统级隔离：** 身份密钥与 POSIX 配置以 `0600` 原子写入；POSIX 剪贴板落盘目录为当前用户私有 `0700`；Windows `LocalSystem` 锁屏服务从 ACL 锁紧的 `%ProgramData%\OpenSynergy\bin\` 运行并将接收文件写入活动用户私有 `%LOCALAPPDATA%\Temp`。

## 路线图

已在 **0.0.6** 完成：全平台深度多网卡适配与兼容（macOS、Windows 7 SP1 x86 / 10/11 x64、Linux） —— 跨平台结构化网卡发现与优先级评分（macOS `SystemConfiguration` + RFC 3927 `/32` 链路本地掩码归一化、Windows `GetAdaptersAddresses` 网关与 `Ipv4Metric` 跃点数、Linux `sysfs` + `/proc/net/route`）；UDP 局域网自动发现升级为按每张网卡独立绑定套接字广播与探测（`IP_BOUND_IF` / `IP_UNICAST_IF` / `SO_BINDTODEVICE`）+ 联合 `poll`/`select` 接收、主机严格网卡隔离、同网段回包亲和与向下兼容多 IP 广播扩展；TCP 建连升级为 Happy-Eyeballs 并行多地址 `TcpConnection::connectToAny`（支持逗号分隔多网卡备用 `serverHost` 并防止黑洞/失联网卡阻塞可达网卡）及同指纹多网卡故障转移防抖动；新增 `networkInterface` 配置持久化与 CLI `--interface` / `--list-interfaces`；macOS 与 Windows 统一新增概览页全量网卡/IP 下拉（单网卡复制 + 3 秒热插拔自动刷新）与「偏好设置 → 安全与高级」**绑定网卡**选择（支持物理/直连/VPN/虚拟网卡与离线绑定保护）；自动化回归测试扩充至 **290 项断言**，在 Release、ASan+UBSan 与 TSan 下全量通过。

已在 **0.0.5** 完成：跨平台桌面端 UI 与交互体验全面重构 —— 摒弃碎片化多弹窗设计，在 macOS（原生 AppKit 浅/深色自适应表面、半透明侧边栏与 SF Symbols）与 Windows（现代扁平白卡片、双缓冲自绘侧边栏、分段标签与高亮主操作按钮，100% 兼容 Windows 7 SP1 x86 及 Windows 10/11 x64）上打造完全统一的单窗口现代工具台；左侧统一 5 页导航（**概览** / **屏幕与设备** / **偏好设置** / **运行日志** / **帮助与关于**）搭配底栏实时状态卡、右上角常驻操作栏（**保存配置** + 未保存状态指示 + **启动/停止共享**）与全局上下文横幅（权限引导 / 新设备审批 / 剪贴板进度）；将「屏幕布局」与「控制机器列表」合二为一为「**屏幕与设备**」一体化页面并升级蓝图画布与单机独立调优栏；将「**偏好设置**」按「**常规与系统 / 输入与剪贴板 / 安全与高级**」三分栏重新组织；统一顶部菜单栏（**服务 / 视图 / 工具 / 帮助**）、跨平台快捷键（`Cmd/Ctrl+1..5`、`Cmd/Ctrl+,`、`Cmd/Ctrl+R`、`Cmd/Ctrl+S`、`Cmd/Ctrl+E`、`F1`）与托盘菜单；下沉统一导航模型与双语格式化逻辑至 `GuiModel`，自动化回归测试扩充至 **250 项断言**。

已在 **0.0.4** 完成：Windows 锁屏与 UAC 后台服务体验及稳定性全面升级 —— 默认勾选 `windowsService=1` 点击「启动共享」自动以锁屏服务启动（取消 UAC 支持一键降级前台模式、保存配置支持提示立即重启服务生效）、主界面与托盘实时显示服务连接状态（`service.status`）并增量追尾服务日志（`service.log`）、工作进程附加 `TokenUIAccess=1` 提权与回退、2 秒会话切换防抖不断连、STA COM 与 `SEE_MASK_NOASYNC` 修复 Win7 UAC 提权崩溃、`%TEMP%\OpenSynergy-crash.log` 崩溃日志、`WinSta0` 自动恢复与更快 `Winlogon` 桌面跟随及非零微移唤醒黑屏；macOS/Windows 共享锚点拖拽会话 `LayoutDragSession` 重写屏幕布局拖拽（彻底解决高频触控板/鼠标微步长卡磁吸问题，新增防抖与取消回滚）；移除 `ScrollLock` 锁屏快捷键劫持（改为正常转发按键），自动化回归测试扩充至 **237 项断言**。

已在 **0.0.3** 完成：全仓库 P0~P2 安全、并发与稳定性彻底修复 —— `OSE2` 加密握手升级（CPace-X25519 PAKE + 严格 Msg 3 确认 + 256 位 TOFU 服务端公钥钉扎）、Windows `LocalSystem` 锁屏服务二进制/配置/临时目录安全隔离与 GDI+ 防劫持、Linux `XFixes` 事件驱动剪贴板与安全 `fork/execvp("xclip")` 全 `TARGETS` 支持、X25519 UB 修复、光标过渡串行化与主机修饰键连发防卡键、多邻居与 L 型布局引擎、macOS/Windows GUI 线程安全与双语实时切换完善、NSIS x64 升级卸载与 MSVC 清单冲突修复，以及 ASan/UBSan/TSan 全套自动化回归门禁（224 项断言）。

已在 **0.0.2** 完成：Noise_XX 端到端加密与 PIN/TOFU 配对、UDP 局域网自动发现与一键批准、多显示器虚拟桌面与热分辨率同步、Ctrl↔Cmd 互换与单机调优、死角保护与边缘延迟/修饰键/双击切屏、全局快捷键、菜单栏/系统托盘与开机自启、流式零内存放大剪贴板与按需拉取、跨机文件拖拽、Linux X11 CLI 后端、macOS Universal 通用包、双语界面、应用与托盘图标设计及 GitHub Actions CI。

后续探索方向：Wayland 原生 `libei` / XDG RemoteDesktop Portal 后端、Linux 原生 GUI、系统原生延迟渲染剪贴板集成（`WM_RENDERFORMAT` / `NSPasteboardItemDataProvider`）。

## 免责声明

OpenSynergy 是独立的开源项目，与 Symless Ltd 或 Synergy 项目无关，也未获其认可或授权；「Synergy」是 Symless Ltd 的商标。OpenSynergy 是受相同使用场景启发而从零实现的独立项目，使用自研线协议，无法与 Synergy、Barrier 或 Deskflow 互通。

## 许可证

OpenSynergy 以 **GNU 通用公共许可证第 3 版（GPL-3.0）** 授权。完整许可证文本见 [LICENSE](LICENSE)。

Copyright (C) 2026 dtcjf.
