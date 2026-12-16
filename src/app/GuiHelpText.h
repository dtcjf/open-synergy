#pragma once
#include <string>

namespace osyn::ui {

// Concise inline guidance & tooltips shared by macOS and Windows GUIs (UTF-8).
inline constexpr const char* kAppSubtitle =
    u8"局域网跨系统键鼠共享（支持 macOS / Windows 7+ 双向互联）";

inline constexpr const char* kRoleServerDesc =
    u8"主机模式：使用本机连接的物理键盘和鼠标；将光标移至下方画布中「亮绿色共享边」即可无缝切换控制相邻被控机。";

inline constexpr const char* kRoleClientDesc =
    u8"被控机模式：接收主机的键鼠操作。请填写主机的局域网 IP，并确保「本机名称」与主机屏幕列表中的名称完全一致。";

inline constexpr const char* kRoleRunningLockHint =
    u8"共享运行中（停止服务后可修改角色、名称、端口与主机 IP；主机端屏幕布局支持运行中实时拖动生效）";

inline constexpr const char* kTooltipRole =
    u8"选择本机承担的角色：\n• 主机 (Server)：连接物理键鼠的电脑，负责捕获输入并转发。\n• 被控机 (Client)：被远程控制的电脑，只需连接主机 IP。";

inline constexpr const char* kTooltipName =
    u8"本机的屏幕标识名称（区分大小写）。\n被控机的「本机名称」必须与主机屏幕列表中添加的名称完全一致，否则主机将拒绝连接。";

inline constexpr const char* kTooltipPort =
    u8"局域网 TCP 通信端口（默认 24800）。\n主机与被控机端口必须保持一致，且主机系统防火墙需放行该入站端口。";

inline constexpr const char* kTooltipServerHost =
    u8"仅被控机模式需要填写：请输入主机窗口顶部显示的「本机局域网 IP」（例如 192.168.1.20）。";

inline constexpr const char* kTooltipBackend =
    u8"输入捕获与注入方式：\n• 真实键鼠 (默认)：正常使用时请选择此项。\n• 虚拟测试 (Null)：不捕获也不注入真实键鼠，仅用于无权限连通性调试。";

inline constexpr const char* kTooltipSaveConfig =
    u8"将当前角色、网络配置与屏幕布局保存到配置文件（~/.open-synergy.conf），下次启动自动加载。";

inline constexpr const char* kTooltipCopyIp =
    u8"复制本机局域网 IP 到剪贴板，便于粘贴到被控机的「主机 IP」栏。";

inline constexpr const char* kTooltipLayoutCanvas =
    u8"点击选中屏幕，按住拖动可调整屏幕相对位置（松手自动磁吸对齐）；\n相邻屏幕间出现亮绿色粗边，表示鼠标移至该边缘即可穿越切换。";

inline constexpr const char* kTooltipQuickPlace =
    u8"先在画布或列表中选中一台被控机，再点击方向按钮，可一键紧贴主机对应边缘并居中对齐。";

inline constexpr const char* kServerLayoutHint =
    u8"拖动屏幕块排列相对位置（松手自动磁吸），或选中被控机点击下方方向键一键对齐；亮绿色粗边为可穿越边缘，运行中修改即时生效。";

inline constexpr const char* kLegendText =
    u8"图例：  [蓝] ★ 本机(主机)    [绿] ● 在线被控机    [灰] ○ 离线被控机    [亮绿线] ⇄ 可穿越边缘    [金框] ▶ 当前控制中";

inline constexpr const char* kClientGuideSteps =
    u8"快速连接步骤（被控机端）：\n"
    u8"1. 在主机电脑打开 OpenSynergy，选择「主机 (Server)」，在屏幕管理中添加一台被控机（名称须与上方「本机名称」完全一致），拖动排列好位置后点击「启动共享」。\n"
    u8"2. 将主机窗口顶部显示的局域网 IP 填入上方「主机 IP」栏，确保端口一致（默认 24800）。\n"
    u8"3. 点击右上角「启动共享」连接主机；连上后状态栏会显示「已连接」，网络波动时会自动重连。\n"
    u8"4. 将主机鼠标移向主画布中的「亮绿色共享边」即可跨屏控制本机；移回对应边缘即返回主机。\n\n"
    u8"说明：\n"
    u8"• 本机屏幕分辨率会在握手成功后自动上报给主机，主机画布将自动调整对应屏幕尺寸并保持相邻边缘对齐。\n"
    u8"• 切出或断线时会自动释放所有已按下的键盘和鼠标按键，避免出现卡键。\n"
    u8"• 当前为局域网明文协议，请仅在可信的家庭或办公内网环境中使用。";

inline constexpr const char* kClientGuideStepsWin =
    u8"快速连接步骤（被控机端）：\r\n"
    u8"1. 在主机电脑打开 OpenSynergy，选择「主机 (Server)」，在屏幕管理中添加一台被控机（名称须与上方「本机名称」完全一致），拖动排列好位置后点击「启动共享」。\r\n"
    u8"2. 将主机窗口顶部显示的局域网 IP 填入上方「主机 IP」栏，确保端口一致（默认 24800）。\r\n"
    u8"3. 点击右上角「启动共享」连接主机；连上后状态栏会显示「已连接」，网络波动时会自动重连。\r\n"
    u8"4. 将主机鼠标移向主机画布中的「亮绿色共享边」即可跨屏控制本机；移回对应边缘即返回主机。\r\n\r\n"
    u8"注意事项（Windows）：\r\n"
    u8"• 本机分辨率会在握手后自动上报给主机，主机画布会自动同步尺寸。\r\n"
    u8"• 请确认 Windows 防火墙允许 OpenSynergy 访问局域网；如需远程控制管理员权限窗口，请右键以「管理员身份」运行本软件。\r\n"
    u8"• 系统安全限制：UAC 提权弹窗、锁屏界面与 Ctrl+Alt+Del 无法远程注入；当前为局域网明文协议，请仅在可信内网使用。";

inline constexpr const char* kFullHelpTitle = u8"OpenSynergy 使用说明与功能介绍";

inline constexpr const char* kFullHelpBody =
    u8"【一、软件简介】\n"
    u8"OpenSynergy 是一款轻量级局域网键鼠共享工具，可用一套物理键盘和鼠标无缝控制多台 macOS 与 Windows（含 Windows 7 SP1 x86）电脑。\n"
    u8"• 主机 (Server)：连接物理键盘和鼠标的电脑，负责捕获输入、维护屏幕排列关系，并在光标到达共享边缘时自动切换焦点。\n"
    u8"• 被控机 (Client)：被远程控制的电脑，主动连接主机并注入键鼠事件，自身无需配置屏幕排列。\n"
    u8"• 双向兼容：macOS 和 Windows 均可互为主机或被控机。\n\n"

    u8"【二、快速上手步骤】\n"
    u8"▶ 主机端设置：\n"
    u8"  1. 角色选择「主机 (Server)」，记下窗口顶部显示的「本机 IP」（可点击「复制 IP」）。\n"
    u8"  2. 确认「本机名称」（如 MacPC）与端口（默认 24800）。\n"
    u8"  3. 在「屏幕布局与被控机管理」中填入被控机名称（须与被控机端的「本机名称」完全一致，如 WinPC），点击「添加被控机」。\n"
    u8"  4. 在画布中拖动屏幕方块（或选中后点「放主机左/右/上/下」），使两台屏幕紧贴并出现「亮绿色粗边」。\n"
    u8"  5. 点击右上角「启动共享」（建议同时点击「保存配置」以便下次自动加载）。\n\n"
    u8"▶ 被控机端设置：\n"
    u8"  1. 角色选择「被控机 (Client)」。\n"
    u8"  2. 确认「本机名称」与主机中添加的被控机名称完全一致（区分大小写）。\n"
    u8"  3. 在「主机 IP」中填入主机顶部显示的局域网 IP，端口保持一致，点击「启动共享」。\n"
    u8"  4. 连上后，在主机上把鼠标移向画布中「亮绿色共享边」对应的屏幕边界，即可跨屏操作被控机。\n\n"

    u8"【三、页面功能详解】\n"
    u8"• 屏幕布局画布：蓝色（★）代表本机主机，绿色（●）代表已连接的被控机，灰绿色（○）代表等待连接的被控机；金色外框（▶ 控制中）代表当前键鼠焦点所在屏幕；亮绿色粗边（⇄）代表光标可穿越切换的有效边缘。\n"
    u8"• 磁吸对齐与快捷布局：拖动屏幕接近相邻边缘会自动磁吸对齐，松手后自动避免重叠；也可选中被控机点击「放主机左/右/上/下」一键贴边居中。\n"
    u8"• 运行中热更新：主机启动共享后，仍可随时在画布中拖动调整布局或增删被控机，无需重启服务；被控机连上后也会自动同步其真实分辨率。\n"
    u8"• 断线重连与防卡键：被控机在网络断开或主机重启后会自动指数退避重连；跨屏切换或断线时会自动释放所有已按下的键盘和鼠标按键，防止卡键。\n"
    u8"• 输入后端选项：「真实键鼠」为正常使用模式；「虚拟测试 (Null)」不捕获/不注入真实输入，仅用于开发调试或无权限测试网络连通性。\n"
    u8"• 配置文件：点击「保存配置」会写入用户目录下的 .open-synergy.conf（INI 文本格式，双端通用，并与 CLI 共享）。\n\n"

    u8"【四、权限、防火墙与常见问题】\n"
    u8"• macOS 辅助功能权限：无论作为主机还是被控机，都必须在「系统设置 → 隐私与安全性 → 辅助功能」中勾选允许 OpenSynergy，授权后请完全退出并重启应用。若重新编译或覆盖了 .app，请先从列表中移除再重新勾选。\n"
    u8"• Windows 防火墙与权限：主机端需在 Windows 防火墙放行入站 TCP 端口（默认 24800）。若捕获钩子启动失败，或需要远程操作高权限/管理员窗口，请右键以「管理员身份运行」OpenSynergy。\n"
    u8"• 日志提示 unknown client：表示被控机的「本机名称」未添加到主机，或大小写不一致，请核对两端名称。\n"
    u8"• 光标移到边缘无法切换：请检查（1）主机画布中两屏之间是否显示「亮绿色粗边」；（2）被控机状态是否为「● 在线」；（3）macOS 权限是否已生效。\n\n"

    u8"【五、安全提示与已知限制】\n"
    u8"• 本版本采用局域网明文 TCP 协议，请仅在可信的家庭或办公内网使用，切勿暴露至公网。\n"
    u8"• 按键基于 USB HID 标准键码跨平台映射，暂不支持非美式键盘布局、死键及 IME 组合输入。\n"
    u8"• 受操作系统安全机制限制：Windows 的 UAC 弹窗、Ctrl+Alt+Del 与高完整性窗口（UIPI），以及 macOS 的锁屏/登录界面无法远程控制。\n"
    u8"• 剪贴板同步、文件拖拽、TLS 加密与主机多显示器支持将在后续版本规划中提供。";

}  // namespace osyn::ui
