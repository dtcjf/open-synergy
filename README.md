# OpenSynergy

一套键鼠控制多台不同操作系统的电脑——Synergy 核心子集的开源复刻实现。
主机（server）接物理键盘鼠标，把输入事件经局域网发给被控机（client）注入；
光标移出屏幕边缘自动切到相邻的被控机。

## 支持平台

| 平台 | 架构 | 说明 |
| --- | --- | --- |
| macOS 11+ | Apple Silicon (arm64) | 原生 `.app`，CGEventTap 捕获 / CGEvent 注入 |
| Windows 7 SP1 | 32 位 (x86) | LL Hook 捕获 / SendInput 注入，静态 CRT 免运行库 |

双向支持：macOS 和 Windows 都能当主机或被控机。

## 功能（MVP）

- 鼠标移动 / 点击 / 拖拽 / 滚轮、键盘全键（含修饰键组合）转发
- 屏幕边缘自动切换（可视化布局编辑器拖拽屏幕框定相邻关系）
- 手动 IP 添加被控机、断线自动重连、切换/断线时强制释放按键防卡键
- 剪贴板同步：文字、图片（截图）、文件/文件夹（详见下文）
- 配置文件双端通用（INI 式文本）

非目标（预留扩展位，二期）：文件拖拽、TLS 加密与配对、自动发现、多显示器主机。
**MVP 是局域网明文协议，只能在可信的家庭/办公内网使用。**

## 已知限制

- 主机光标触到屏幕边缘像素即切换（操作系统把光标钳在边缘内，无法感知"再往外移"）
- 非美式键盘布局、死键、IME 组合输入不支持（按键以 HID 用法码 + 扫描码传输）
- Windows：普通前台模式下，UAC 安全桌面、锁屏/登录界面及更高完整性进程（UIPI）下注入被系统拒绝；**在 Windows 端点击「启用锁屏服务」（或运行 `open-synergy-cli.exe --install-service --config <conf>`）安装 `LocalSystem` 后台服务后，即可在锁屏、登录界面及 UAC 弹窗下正常控制**。Ctrl+Alt+Del 仍受 Windows 安全策略限制。
- macOS：锁定屏幕 / 登录窗口下不可控

## 构建

### macOS（Apple Silicon）

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/synergy-tests     # 单元 + 回环集成测试
open build/OpenSynergy.app
```

打包：`scripts/package-macos.sh` 生成 `dist/OpenSynergy-macOS-arm64.zip`。

### Windows 7 32 位（需在 Windows 机器/云端构建机上执行）

必须使用 **Visual Studio 2019 (v142)**——VS2022 已放弃 Windows 7 目标。

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-windows.ps1
```

脚本以 `-A Win32` 配置 x86、静态 CRT（`/MT`），在干净的 Win7 SP1 上免安装运行。
本节的云端/Windows 构建机验证是 Windows 二进制的交付前置步骤。

### Windows 7 32 位安装包（GitHub Codespaces 交叉编译，推荐）

Codespaces 是 Linux 环境、装不了 VS2019。仓库带 `.devcontainer/`，在
GitHub 上打开本仓库的 Codespace（会自动装 MinGW-w64 与 NSIS），然后：

```sh
./scripts/build-windows-cross.sh
```

也可纯命令行：`gh codespace create -R dtcjf/open-synergy -b main` 后在其
终端里跑同一脚本。脚本用 MinGW-w64 **i686 posix 线程变体**交叉编译
（`cmake/mingw-i686-win7.cmake`，`_WIN32_WINNT=0x0601`、子系统版本 6.1、
静态 libgcc/libstdc++/libwinpthread），再用 NSIS 打安装包到 `dist/`：

- `dist/OpenSynergy-0.1.0-win7-x86-setup.exe`——NSIS 安装包（管理员安装、
  开始菜单快捷方式、卸载项）
- `dist/OpenSynergy-0.1.0-win32-portable.zip`——免安装版

注意两点：(1) Debian/Ubuntu 的 MinGW 默认是 win32 线程模型（无
`std::thread`），脚本会自动选 `-posix` 变体；(2) 必须用默认 CRT 为
系统 `msvcrt.dll` 的工具链（Debian/Ubuntu），UCRT 工具链（api-ms-win-crt-*）
在干净 Win7 上跑不了——脚本打包前会审计 PE 导入表（x86、子系统 6.1、无
api-ms-win-*/VC++/libstdc++ 导入）并输出 SHA-256。PE 审计不是运行验证，
正式发布前仍需在真实 Win7 SP1 机器上实测。

## 使用

1. 两台机器都安装并打开 OpenSynergy（GUI），窗口顶部会自动显示「本机局域网 IP」（可一键复制），点击右上角「使用说明」可随时查看完整功能与排查指引。
2. 主机：角色选「主机 (Server)」，确认「本机名称」（如 `MacPC`），在「屏幕布局与被控机管理」中填入被控机名称（需与被控机端的「本机名称」一致，如 `WinPC`），点「添加 / 更新」，在画布拖动屏幕框或使用「放主机左/右/上/下」快捷定位（松手自动磁吸对齐，相邻边缘高亮亮绿粗边），点「启动共享」。
3. 被控机：角色选「被控机 (Client)」，确认「本机名称」与主机中添加的名称一致，「主机 IP」填入主机的局域网 IP，点「启动共享」。
4. 在主机上把光标推向亮绿粗边对应的屏幕边缘即可切换；把光标从被控机推回对应边缘即可返回。

macOS 权限：**无论是主机（Server）还是被控机（Client）**，首次启动都会请求"辅助功能"权限（捕获与注入事件均需要）。请到
系统设置 → 隐私与安全性 → 辅助功能 中启用 **OpenSynergy** 并重启该应用
（权限按应用签名授予，CLI 裸二进制不适合直接运行实机模式，请用 `.app`；重新编译覆盖 `.app` 后如权限失效，请在辅助功能列表中移除再重新勾选）。

Windows：防火墙放行 OpenSynergy（主机需放行入站 TCP 24800），被控机需能直连主机 IP。

### 剪贴板同步

两端都勾选「同步剪贴板（文字/图片/文件）」（默认开启，配置项 `clipboard=1`）后：

- 光标从主机切入被控机时，主机剪贴板自动同步到该被控机；被控机获得焦点期间主机上新复制的内容也会即时推送。
- 从被控机切回（或切到另一台被控机）时，在被控机上复制的内容同步到主机，并转发给当前受控的被控机。
- 支持：纯文本（自动转换换行符）、图片（PNG 交换；Windows 侧写入 CF_DIB + PNG）、在访达/资源管理器中复制的文件与文件夹。
  收到的文件先写入目标机系统临时目录下的 `OpenSynergy-Clipboard/`（只保留最近两次），再以文件形式放入剪贴板，直接「粘贴」即可。
- 单次同步上限默认 100MB（`clipboardMaxMB`，最大 1024），超限内容不同步并在日志中提示。传输走低优先级分块，不影响键鼠延迟。
- macOS 读取「桌面/文稿/下载」中的文件时系统可能弹出文件访问授权，请允许。

### Windows 锁屏 / UAC 支持（后台服务）

Windows 将锁屏、开机登录界面与 UAC 弹窗隔离在 `WinSta0\Winlogon` 安全桌面中，普通进程（即便是管理员）无法向其注入键鼠事件。
要像 Synergy 一样在锁屏状态下继续控制 Windows：

1. 在 Windows 端打开 OpenSynergy，配置好角色、名称、端口、主机 IP 并点击「保存配置」。
2. 点击顶部「**启用锁屏服务**」（在 UAC 弹窗中点击「是」）。
   - 安装的 Windows 服务名：`OpenSynergy`（`LocalSystem`、开机自启）。
   - 服务运行在 Session 0，会自动将工作进程 `open-synergy-cli.exe --service-worker` 以 `SYSTEM` 身份启动到当前活跃交互会话（`WTSGetActiveConsoleSessionId`）。
   - 输入注入与捕获钩子线程通过 `OpenInputDesktop` + `SetThreadDesktop` 自动跟随 `Default ↔ Winlogon` 桌面切换；剪贴板同步在锁屏桌面自动跳过以防泄露。
   - 配置文件会复制到 `%ProgramData%\OpenSynergy\open-synergy.conf`（支持中文用户名及开机未登录状态），运行日志写入 `%ProgramData%\OpenSynergy\service.log`。
3. 命令行同样支持（管理员权限）：
   ```cmd
   open-synergy-cli.exe --install-service --config C:\path\to\.open-synergy.conf
   open-synergy-cli.exe --stop-service
   open-synergy-cli.exe --start-service
   open-synergy-cli.exe --uninstall-service
   ```
4. 卸载软件时会自动停止并移除该服务。

### 光标说明

控制被控机期间，主机光标被停泊在主屏中心并隐藏（macOS 使用 `SetsCursorInBackground` + `CGDisplayHideCursor` 隐藏光标、
以每事件硬件增量 `kCGMouseEventDeltaX/Y` 精确转发位移，并在后台漂移超限时自动回中与剔除回中跳变；Windows 低级钩子吞掉移动并钉回中心，
其他软件注入的鼠标移动同样会被拦截转发）。

配置文件保存在 `~/.open-synergy.conf`，GUI 与 CLI 共用同一格式：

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

## CLI（无界面 / 脚本 / 测试）

```sh
# 主机（演示模式：null 后端 + 合成事件，无需权限即可双机房验证切换逻辑）
open-synergy-cli --backend null --role server --name HostPC --port 24931 \
  --client 'ClientA=1920,0,1920,1080@127.0.0.1' --demo

# 被控机
open-synergy-cli --backend null --role client --name ClientA \
  --server-host 127.0.0.1 --port 24931
```

`--backend real`（默认）使用真实捕获/注入；`--no-clipboard` 关闭剪贴板同步；`--help` 查看全部选项。

## 架构

```
src/core/      协议编解码(12字节帧头) / TCP 网络 / 布局几何 / 配置 / 引擎 / HID 映射表 / 剪贴板模型与同步
src/platform/  平台抽象接口 IScreenInfo / IInputInjector / IInputCapture / IClipboard
  macos/       CGEventTap + CGEvent 注入 + 权限检测 + NSPasteboard
  windows/     WH_KEYBOARD_LL/WH_MOUSE_LL + SendInput + 剪贴板（仅 Win7 可用 API，GDI+ 动态加载）
src/app/       CLI、macOS AppKit GUI、Windows Win32 GUI、Info.plist
tests/         协议/布局/键码映射/配置单测 + 双引擎回环集成测试
```

- 线协议以 USB HID 用法码为标准键码（macOS 虚拟键码、Windows 扫描码互不兼容），两端各维护映射表（`src/core/KeyMap.cpp`）。
- 鼠标用绝对坐标（被控机屏幕像素空间），不受两端鼠标加速设置影响。
- 引擎（`src/core/Engine.cpp`）是唯一持有切换状态机的一方：主机以主屏原点算虚拟桌面坐标，
  进入被控机后把本地光标"停泊"在屏幕中心、用其位移增量推进被控机虚拟坐标，越界即切换；
  被控机只是无状态注入端。

## 测试

```sh
cmake --build build && ./build/synergy-tests   # macOS 本机
ctest --test-dir build                          # 同样可用
```

覆盖：帧编解码（含分片喂入/坏数据）、布局相邻与越界判定、双端 HID 映射、
配置往返、server/client 双引擎回环（切换、按键转发、返回释放）、剪贴板序列化/分块重组/路径净化/
文件落盘，以及双引擎剪贴板同步（切入下发、切回上传、不回环）。
