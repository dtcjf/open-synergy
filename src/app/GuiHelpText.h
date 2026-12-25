#pragma once
#include "I18n.h"
#include <string>

namespace osyn::ui {

// Concise inline guidance & tooltips shared by macOS and Windows GUIs (UTF-8).
inline constexpr const char* kAppSubtitle =
    u8"局域网跨系统键鼠共享（支持 macOS / Windows 7+ 双向互联）";
inline constexpr const char* kAppSubtitleEn =
    "Cross-Platform LAN Software KVM (macOS / Windows 7+ / Linux X11)";

inline constexpr const char* kRoleServerDesc =
    u8"主机模式：使用本机连接的物理键盘和鼠标；可在左侧「屏幕与设备」页面拖动排列被控机屏幕。";
inline constexpr const char* kRoleServerDescEn =
    "Host mode: uses the physical keyboard and mouse on this machine; arrange clients in Screens & Devices.";

inline constexpr const char* kRoleClientDesc =
    u8"被控机模式：接收主机的键鼠操作。填写主机局域网 IP 或点击「扫描」发现主机，并确保本机名称与主机一致。";
inline constexpr const char* kRoleClientDescEn =
    "Client mode: receives keyboard and mouse input from the Host. Enter the Host LAN IP or scan LAN hosts below.";

inline constexpr const char* kRoleRunningLockHint =
    u8"共享运行中：停止共享后可切换角色或修改网络/安全参数；屏幕布局、单机选项、剪贴板与语言均支持运行中实时生效。";
inline constexpr const char* kRoleRunningLockHintEn =
    "Sharing is running: stop sharing to change role, network, or security; layout, per-client options, clipboard, and language apply live.";

inline constexpr const char* kTooltipRole =
    u8"选择本机承担的角色：\n• 主机 (Server)：连接物理键鼠的电脑，负责捕获输入并转发。\n• 被控机 (Client)：被远程控制的电脑，只需连接主机 IP。";
inline constexpr const char* kTooltipRoleEn =
    "Choose this machine's role:\n• Host (Server): has the physical keyboard & mouse and forwards input.\n• Client: controlled remotely by connecting to the Host IP.";

inline constexpr const char* kTooltipName =
    u8"本机的屏幕标识名称（区分大小写）。\n被控机的「本机名称」必须与主机屏幕列表中添加的名称完全一致，否则主机将拒绝连接。";
inline constexpr const char* kTooltipNameEn =
    "Case-sensitive screen identifier for this machine.\nA Client's Name must match the name registered on the Host (or be approved on connect).";

inline constexpr const char* kTooltipPort =
    u8"局域网 TCP 通信端口（默认 24800）。\n主机与被控机端口必须保持一致，且主机系统防火墙需放行该入站端口。";
inline constexpr const char* kTooltipPortEn =
    "LAN TCP port (default 24800).\nHost and Client must use the same port, and the Host firewall must allow inbound TCP on this port.";

inline constexpr const char* kTooltipServerHost =
    u8"仅被控机模式需要填写：请输入主机窗口显示的「本机 IP」（例如 192.168.1.20）。\n多网卡主机支持用英文逗号分隔多个备用地址（例如 10.0.0.1, 192.168.1.20），连接时会自动并发竞速并故障切换。";
inline constexpr const char* kTooltipServerHostEn =
    "Required in Client mode: enter the Host's LAN IP (e.g. 192.168.1.20) or pick one via LAN Discovery.\nMulti-NIC hosts support comma-separated fallback IPs (e.g. 10.0.0.1, 192.168.1.20) with parallel fast connect.";

inline constexpr const char* kTooltipBackend =
    u8"输入捕获与注入方式：\n• 真实键鼠 (默认)：正常使用时请选择此项。\n• 虚拟测试 (Null)：不捕获也不注入真实键鼠，仅用于无权限连通性调试。";
inline constexpr const char* kTooltipBackendEn =
    "Input capture/injection backend:\n• Real (default): normal keyboard and mouse sharing.\n• Null Test: no real capture or injection; for connectivity diagnostics only.";

inline constexpr const char* kTooltipSaveConfig =
    u8"将当前角色、网络配置、界面语言与屏幕布局保存到配置文件（~/.open-synergy.conf），下次启动自动加载。";
inline constexpr const char* kTooltipSaveConfigEn =
    "Save the current role, network settings, UI language, and screen layout to ~/.open-synergy.conf for automatic loading next launch.";

inline constexpr const char* kTooltipCopyIp =
    u8"复制当前下拉框选中网卡的纯 IPv4 地址到剪贴板，便于粘贴到被控机的「主机 IP」栏。";
inline constexpr const char* kTooltipCopyIpEn =
    "Copy the currently selected adapter's IPv4 address to the clipboard for pasting into a Client's Host IP field.";

inline constexpr const char* kTooltipNetworkInterface =
    u8"选择 OpenSynergy 绑定的网络接口：\n• 自动（全部物理网卡，推荐）：主机监听全部网卡并向所有物理局域网卡广播发现，被控机自动选择可达链路。\n• 指定网卡：主机仅在该网卡监听与广播，被控机强制从该网卡出站（适用于多网卡隔离、双机直连、VPN 或虚拟机网段）。";
inline constexpr const char* kTooltipNetworkInterfaceEn =
    "Choose which network interface OpenSynergy binds to:\n• Auto (All Physical NICs, recommended): Host listens & advertises on all physical LAN adapters; Client auto-selects reachable routes.\n• Specific NIC: pins Host listening/discovery or Client outbound traffic to that exact adapter (ideal for multi-NIC isolation, direct cable, VPN, or VMs).";

inline constexpr const char* kClipboardSyncLabel = u8"同步剪贴板（文字/图片/文件）";

inline constexpr const char* kTooltipClipboardSync =
    u8"在主机与被控机之间共享剪贴板，支持文字、图片（截图）以及在访达/资源管理器中复制的文件和文件夹。\n"
    u8"• 光标切入被控机时，主机剪贴板自动同步过去；从被控机切回时，在被控机上复制的内容同步回主机。\n"
    u8"• 收到的文件先保存到系统临时目录（OpenSynergy-Clipboard），再在目标机直接「粘贴」即可。\n"
    u8"• 单次同步上限默认 100MB（配置文件 clipboardMaxMB 可调）；两端都需开启。";
inline constexpr const char* kTooltipClipboardSyncEn =
    "Share text, images, and copied files/folders between Host and Clients.\n"
    "• Clipboard syncs automatically when switching screens.\n"
    "• Received files are streamed to the system temp folder (OpenSynergy-Clipboard) and placed on the clipboard ready to paste.\n"
    "• Default size limit is 100 MB (adjustable via clipboardMaxMB); enable on both ends.";

inline constexpr const char* kTooltipLockScreenService =
    u8"安装并启动 Windows 后台服务（LocalSystem），使 OpenSynergy 在 Windows 锁屏界面（Win+L）、开机登录界面以及 UAC 提权弹窗下也能保持连接并继续控制。\n"
    u8"• Windows 端默认勾选此模式，点击主界面「启动共享」会自动以锁屏后台服务启动并在主界面实时显示状态与日志。\n"
    u8"• 修改配置保存后可选择立即重启服务生效；如需卸载服务，可点「卸载服务」或通过控制面板卸载软件。";
inline constexpr const char* kTooltipLockScreenServiceEn =
    "Install and start the Windows LocalSystem background service so OpenSynergy stays connected and controllable on the Lock Screen (Win+L), Sign-In screen, and UAC prompts.\n"
    "• Enabled by default on Windows: Start Sharing launches via the service and displays live status/logs in the main window.\n"
    "• Restart the service when prompted after saving configuration changes.";

inline constexpr const char* kTooltipLayoutCanvas =
    u8"点击选中屏幕，按住拖动可调整屏幕相对位置（松手自动磁吸对齐）；\n相邻屏幕间出现亮绿色粗边，表示鼠标移至该边缘即可穿越切换。";
inline constexpr const char* kTooltipLayoutCanvasEn =
    "Click and drag screens to arrange them (edges snap on release).\nA bright green edge marks a boundary the cursor can cross.";

inline constexpr const char* kTooltipQuickPlace =
    u8"先在画布或列表中选中一台被控机，再点击方向按钮，可一键紧贴主机对应边缘并居中对齐。";
inline constexpr const char* kTooltipQuickPlaceEn =
    "Select a client in the canvas or list, then click a direction button to snap it flush against that side of the Host.";

inline constexpr const char* kTooltipLanguage =
    u8"切换界面语言（跟随系统 / 简体中文 / English），即时刷新全部窗口与菜单并自动保存到配置文件。";
inline constexpr const char* kTooltipLanguageEn =
    "Switch UI language (System Auto / 简体中文 / English). Updates all windows and menus immediately and saves automatically.";

inline constexpr const char* kServerLayoutHint =
    u8"拖动屏幕块排列相对位置（松手自动磁吸），或选中被控机点右上角方向键贴边；亮绿色粗边可跨屏，运行中实时生效。";
inline constexpr const char* kServerLayoutHintEn =
    "Drag screens to arrange (snaps on release) or use Quick Place above. Bright green edges are crossable and apply live.";

inline constexpr const char* kLegendText =
    u8"图例：  [蓝] ★ 本机(主机)    [绿] ● 在线被控机    [灰] ○ 离线被控机    [亮绿线] ⇄ 可穿越边缘    [金框] ▶ 当前控制中";

inline constexpr const char* kFullHelpTitle = u8"OpenSynergy 使用说明与功能介绍";
inline constexpr const char* kFullHelpTitleEn = "OpenSynergy User Guide & Feature Overview";

// Dynamic bilingual accessors (always follow osyn::i18n::currentLang()).
inline const char* appSubtitle() { return i18n::tr(kAppSubtitle, kAppSubtitleEn); }
inline const char* roleServerDesc() { return i18n::tr(kRoleServerDesc, kRoleServerDescEn); }
inline const char* roleClientDesc() { return i18n::tr(kRoleClientDesc, kRoleClientDescEn); }
inline const char* roleRunningLockHint() { return i18n::tr(kRoleRunningLockHint, kRoleRunningLockHintEn); }
inline const char* tooltipRole() { return i18n::tr(kTooltipRole, kTooltipRoleEn); }
inline const char* tooltipName() { return i18n::tr(kTooltipName, kTooltipNameEn); }
inline const char* tooltipPort() { return i18n::tr(kTooltipPort, kTooltipPortEn); }
inline const char* tooltipServerHost() { return i18n::tr(kTooltipServerHost, kTooltipServerHostEn); }
inline const char* tooltipBackend() { return i18n::tr(kTooltipBackend, kTooltipBackendEn); }
inline const char* tooltipSaveConfig() { return i18n::tr(kTooltipSaveConfig, kTooltipSaveConfigEn); }
inline const char* tooltipCopyIp() { return i18n::tr(kTooltipCopyIp, kTooltipCopyIpEn); }
inline const char* tooltipNetworkInterface() { return i18n::tr(kTooltipNetworkInterface, kTooltipNetworkInterfaceEn); }
inline const char* tooltipClipboardSync() { return i18n::tr(kTooltipClipboardSync, kTooltipClipboardSyncEn); }
inline const char* tooltipLockScreenService() { return i18n::tr(kTooltipLockScreenService, kTooltipLockScreenServiceEn); }
inline const char* tooltipLayoutCanvas() { return i18n::tr(kTooltipLayoutCanvas, kTooltipLayoutCanvasEn); }
inline const char* tooltipQuickPlace() { return i18n::tr(kTooltipQuickPlace, kTooltipQuickPlaceEn); }
inline const char* tooltipLanguage() { return i18n::tr(kTooltipLanguage, kTooltipLanguageEn); }
inline const char* serverLayoutHint() { return i18n::tr(kServerLayoutHint, kServerLayoutHintEn); }
inline const char* fullHelpTitle() { return i18n::tr(kFullHelpTitle, kFullHelpTitleEn); }

inline constexpr const char* kFullHelpBody =
    u8"【一、软件简介】\n"
    u8"OpenSynergy 是一款轻量级局域网键鼠共享工具，可用一套物理键盘和鼠标无缝控制多台 macOS 与 Windows（含 Windows 7 SP1 x86）电脑。\n"
    u8"• 主机 (Server)：连接物理键盘和鼠标的电脑，负责捕获输入、维护屏幕排列关系，并在光标到达共享边缘时自动切换焦点。\n"
    u8"• 被控机 (Client)：被远程控制的电脑，主动连接主机并注入键鼠事件，自身无需配置屏幕排列。\n"
    u8"• 双向兼容：macOS 和 Windows 均可互为主机或被控机。\n\n"

    u8"【二、统一工作台与菜单导航】\n"
    u8"• 左侧导航栏（跨平台统一）：\n"
    u8"    - 概览：切换主机/被控机模式、配置本机名称/端口/主机 IP、局域网扫描、查看加密指纹与快捷开关。\n"
    u8"    - 屏幕与设备：一体化屏幕布局拖拽画布 + 被控机管理列表 + 单机独立选项（Ctrl↔Cmd 互换、滚轮反转、指针倍率）。\n"
    u8"    - 偏好设置：按「常规」「输入与剪贴板」「安全与高级」三大分类集中管理所有参数。\n"
    u8"    - 运行日志：查看实时连接、加密指纹与跨屏日志，支持切换 Debug/Info 级别、复制与导出。\n"
    u8"    - 帮助与关于：查看快捷键速查、完整使用说明与配置文件路径。\n"
    u8"• 顶部操作栏与菜单栏：右上角随时可「保存配置」与「启动/停止共享」；菜单栏统一分为「服务」「视图」「工具」「帮助」，状态栏/系统托盘支持一键启停、切回主机、剪贴板开关与实时语言切换。\n\n"

    u8"【三、快速上手步骤】\n"
    u8"▶ 主机端设置：\n"
    u8"  1. 在「概览」页选择「主机 (Server)」，确认本机名称（如 MacPC）和端口（默认 24800），点击复制「本机局域网 IP」。\n"
    u8"  2. 切换到「屏幕与设备」页，在下方输入被控机名称（须与被控机端的本机名称一致，如 WinPC）并点击「添加 / 更新」。\n"
    u8"  3. 在上方画布中拖动屏幕方块（或选中后点击「← 左 / → 右 / ↑ 上 / ↓ 下」），使两台屏幕紧贴并出现亮绿色共享边。\n"
    u8"  4. 点击右上角「保存配置」，然后点击「启动共享」。\n\n"
    u8"▶ 被控机端设置：\n"
    u8"  1. 在「概览」页选择「被控机 (Client)」，确认「本机名称」与主机添加的名称完全一致（区分大小写）。\n"
    u8"  2. 填写主机的局域网 IP，或直接点击「扫描」从局域网自动发现列表中选择主机并点击「填入」。\n"
    u8"  3. 点击右上角「保存配置」与「启动共享」；连上后，在主机上把鼠标移向亮绿色共享边即可跨屏控制。\n\n"

    u8"【四、功能详解】\n"
    u8"• 屏幕布局画布：蓝色（★）代表本机主机，绿色（●）代表已连接的被控机，灰绿色（○）代表等待连接的被控机；金色外框（▶ 控制中）代表当前键鼠焦点所在屏幕；亮绿色粗边（⇄）代表光标可穿越切换的有效边缘。\n"
    u8"• 磁吸对齐与快捷布局：拖动屏幕接近相邻边缘会自动磁吸对齐，松手后自动避免重叠；也可选中被控机点击「放主机左/右/上/下」一键贴边居中。\n"
    u8"• 运行中热更新：主机启动共享后，仍可随时在「屏幕布局」中拖动调整布局或在「控制机器列表」中增删被控机，无需重启服务；被控机连上后也会自动同步其真实分辨率。\n"
    u8"• 断线重连与防卡键：被控机在网络断开或主机重启后会自动指数退避重连；跨屏切换或断线时会自动释放所有已按下的键盘和鼠标按键，防止卡键。\n"
    u8"• 剪贴板同步：勾选「同步剪贴板」后（两端都需勾选），在一台电脑上复制文字、图片或文件，切换到另一台后直接粘贴即可。光标切入被控机时同步主机剪贴板；切回主机时同步被控机上复制的内容。文件会先传到目标机的临时目录（OpenSynergy-Clipboard）再放入剪贴板，单次上限默认 100MB。\n"
    u8"• 输入后端选项：「真实键鼠」为正常使用模式；「虚拟测试 (Null)」不捕获/不注入真实输入，仅用于开发调试或无权限测试网络连通性。\n"
    u8"• 配置文件：点击「保存配置」会写入用户目录下的 .open-synergy.conf（INI 文本格式，双端通用，并与 CLI 共享）。\n\n"

    u8"【五、权限、防火墙与常见问题】\n"
    u8"• macOS 辅助功能权限：无论作为主机还是被控机，都必须在「系统设置 → 隐私与安全性 → 辅助功能」中勾选允许 OpenSynergy，授权后请完全退出并重启应用。若重新编译或覆盖了 .app，请先从列表中移除再重新勾选。\n"
    u8"• Windows 防火墙与权限：主机端需在 Windows 防火墙放行入站 TCP 端口（默认 24800）。若捕获钩子启动失败，或需要远程操作高权限/管理员窗口，请右键以「管理员身份运行」OpenSynergy。\n"
    u8"• 日志提示 unknown client：表示被控机的「本机名称」未添加到主机，或大小写不一致，请核对两端名称。\n"
    u8"• 光标移到边缘无法切换：请检查（1）主机屏幕布局画布中两屏之间是否显示「亮绿色粗边」；（2）被控机状态是否为「● 在线」；（3）macOS 权限是否已生效。\n\n"

    u8"【六、安全加密、快捷键、语言设置、多网卡兼容与新特性（0.0.6）】\n"
    u8"• 界面语言设置：支持「跟随系统 / 简体中文 / English」，可在「概览」页、「偏好设置 → 常规与系统」、顶部菜单「视图 → 界面语言 / Language」及状态栏/系统托盘菜单中随时切换，全部页面与菜单立即生效并自动保存。\n"
    u8"• 端到端加密与配对（OSE2）：默认启用零依赖 OSE2 协议（Noise_XX + CPace-X25519 PAKE + ChaCha20-Poly1305），客户端自动 256 位 TOFU 钉扎服务端公钥并拦截中间人；可开启 PIN 配对/信任验证，新设备接入时主机顶部支持一键批准（加密模式下请确保主机与被控机均升级至 0.0.3 及以上版本）。\n"
    u8"• 局域网自动发现与多网卡兼容：支持多网卡并发广播与探测、同网段有线优先排序；概览页可按网卡名称查看并精确复制任意网卡 IP；「偏好设置 → 安全与高级」支持按需绑定指定物理/直连/VPN/虚拟网卡；被控机支持逗号分隔多个备用主机 IP 并发竞速连接。\n"
    u8"• 单机效率选项与防误触：在「控制机器列表」中可按被控机单独开启 Ctrl ↔ Cmd 互换、滚轮反转与指针倍率；在「连接配置」中可设置死角保护、切屏延迟、需按 Alt/Ctrl 或双击边缘切屏。\n"
    u8"• 全局快捷键（主机端）：Ctrl+Alt+Esc 紧急返回主机；Ctrl+Alt+1..9 或方向键快速切屏。\n"
    u8"• 流式剪贴板与跨机拖拽：大文件直接流式磁盘读写（极低内存占用），支持按类型过滤、传输取消与按需延迟拉取（Lazy）；按住左键将文件拖过绿边即可跨机传输。\n"
    u8"• 多显示器、唤醒与托盘常驻：支持多显示器虚拟桌面热同步、切入唤醒屏幕、切屏视觉光环提示、状态栏/系统托盘常驻与开机自启；Windows 端默认以锁屏后台服务运行，主界面实时显示服务状态与日志，支持 Win+L 锁屏与 UAC 弹窗下持续控制。";

}  // namespace osyn::ui
