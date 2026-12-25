# RemoteDeskHub 远程连接中心（v1.0.3）

面向 **LoongArch64 / UOS 桌面 20**、**海光 C86 / 银河麒麟 V10 SP1**、**ARM64 / 银河麒麟 V10 SP1** 等信创平台的集成远程维护客户端。交互形态参考 1Remote，在一个程序内统一管理 **SSH / VNC / RDP** 会话，支持会话分组、1Remote 数据导入导出、整体备份恢复与凭据加密存储。

> **开发缘起**：因龙芯笔记本自带远程桌面在 RDP 时会卡死，故自编本软件供日常使用。
> **致谢**：此软件借助了 AI 开发的力量。

---

## 特性

- **统一管理**：分组树、搜索筛选、标签/备注、标签页多会话、系统托盘、Alt+Q 快速连接
- **凭据安全**：AES-256-CBC 加密存入 SQLite（密钥由 `/etc/machine-id` + 用户主目录 + 固定盐派生，每台机器不同）；导出与备份前需通过当前系统用户密码（PAM）验证
- **数据迁移**：导入 / 导出 1Remote 兼容 JSON（按「名称+协议+主机+端口」去重，支持跳过或覆盖）；整体备份 / 恢复含分组、标签、凭据与全部协议选项，恢复前自动快照
- **SSH**：libssh + libvterm 内嵌 ANSI 彩色终端（UTF-8、方向键/功能键）、SFTP 文件面板（列目录/上传/下载/删除、按名称/大小/类型排序）
- **VNC**：libvncclient 内嵌画布、键鼠转发、光标形状同步（v1.0.3 默认「本地光标」，可选「服务器光标」「同时显示两者」）、UltraVNC 风格编码/压缩/画质选项；内置 **SSH 隧道加密**（libssh 本地回环端口转发，断开自动回收）；连接中断自动重连（最多 6 次、间隔 4 秒）
- **RDP**：FreeRDP 2.3 GDI 内嵌画布、分辨率预设、Windows 桌面缩放、真全屏、脏矩形增量刷新、光标形状同步
- **显示模式**：VNC / RDP 均提供「1:1 点对点」「适应窗口」「全屏」独立按钮；真全屏下鼠标悬停屏幕顶部 4% 高度、中间 30% 宽度区域 0.5 秒唤出显示模式面板

---

## 快速开始

| 操作 | 方式 |
|---|---|
| 启动 | 开始菜单 →「RemoteDeskHub 远程连接中心」，或终端执行 `RemoteDeskHub` |
| 快速连接 | **Alt+Q**，或菜单栏「快速连接」/ 托盘菜单 |
| 新建会话 | 「会话 → 新建会话」或 `Ctrl+N` |
| 连接会话 | 双击会话树节点，或右键 →「连接」 |
| 隐藏到托盘 | 标题栏 `↓` 按钮（程序继续在托盘运行） |
| 恢复主窗口 | 双击托盘图标，或右键托盘 →「显示主窗口」 |

> 快捷键统一为 **Alt+Q**（原 Alt+M 在 UKUI/KWin 下被全局占用为「遍历最大化/全屏窗口」）。

---

## 安装

### 方式一：deb 安装包（推荐）

从本仓库 **Releases（v1.0.3）** 下载对应架构的 `.deb` 及附带文件：

| 架构 | 适用平台 |
|---|---|
| `loongarch64` | 龙芯 3A6000 等 + UOS 桌面 20 |
| `amd64` | 海光 C86 / x86_64 + 银河麒麟 V10 SP1 |
| `arm64` | 飞腾 / 鲲鹏 / 瑞芯微等 + 银河麒麟 V10 SP1 |

```bash
sudo dpkg -i remotedeskhub_1.0.3-1_<架构>_<平台>.deb
# 若提示缺少依赖
sudo apt install -f
```

安装后生成 `/usr/bin/RemoteDeskHub`、桌面入口与图标；会话数据位于 `~/.local/share/RemoteDeskHub/RemoteDeskHub/sessions.db`，首次启动会自动迁移旧版 `~/.local/share/RemoteHub/RemoteHub/` 下的会话与快照，凭据加密密钥保持不变。v1.0.3 会把库中旧的「服务器光标」默认值一次性迁移为「本地光标」（仅一次，之后手动选择不被覆盖）。

Releases 同时附带 `X11光标修复包/`（银河麒麟 x11vnc 0.9.16 服务端光标崩溃修复）、`清理脚本.sh`、`使用说明.md`、`安装说明.md`，详见下方「辅助脚本」与对应的说明文档。

### 方式二：源码编译（在目标机原生编译）

依赖：

```bash
sudo apt install qtbase5-dev qt5-qmake freerdp2-dev libvncserver-dev \
                 libssh-dev libvterm-dev libssl-dev zlib1g-dev
```

编译：

```bash
qmake RemoteDeskHub.pro
make -j4
cp RemoteDeskHub ~/bin/RemoteDeskHub
```

> 部分 UOS 系统上 `/usr/bin/qmake` 指向失效的 Qt4，需显式使用 Qt5 路径，例如 `/usr/lib/loongarch64-linux-gnu/qt5/bin/qmake`。
> 源码兼容两类 libvterm：`VTERM_COLOR_IS_RGB` 宏区分麒麟 0.1.2 的 tagged union 与 UOS 0~bzr718 的 RGB 结构；`LIBS` 含 `-lz -ldl` 以兼容麒麟 FreeRDP 2.2 / libssh 静态库。

### 打包 deb

```bash
cd packaging
python3 make_deb.py <arch> <path-to-binary> <out.deb>
```

`packaging/fetch_arm64.py` 与 `packaging/assets/make_icon.py` 为交叉编译准备依赖与生成图标的辅助脚本，普通用户无需使用。

---

## 会话与分组管理

- **快速连接**：无需填写名称/分组/标签；「连接」不入库，「保存并连接」以当前主机 IP 为名称入库；两种方式均写入「历史连接」（最近 10 条，含密码快照，可一键清空）
- **已连接标签页右键**：重新连接 / 保存连接 / 关闭连接
- **分组管理**：新建、重命名、删除分组（删除时组内会话移入「默认分组」，不删除会话；默认分组不可删）
- **导入导出**：1Remote JSON 导入导出、整体备份 / 恢复（恢复前自动保存当前数据快照到 `auto-backups/`）

> 安全提示：1Remote JSON 与备份文件含明文密码，请妥善保管，不要随意分享。

---

## 协议说明

**VNC 鼠标指针模式（v1.0.3 默认「本地光标」）**：会话选项「鼠标指针」提供三种模式——①「本地光标（默认，隐藏服务器绘制）」：服务端发送光标形状（XCursor / RichCursor），经 `GotCursorShape` 同步到本地画布并映射原生形状，不依赖服务端把光标合成进画面；②「服务器光标（隐藏本地）」：由 x11vnc 把真实 X11 光标绘入画面、本地箭头隐藏；③「同时显示两者」。

**VNC 服务端要求**：GNOME Vino 3.22 存在上游 WONTFIX 缺陷（Bug 727411），声明光标伪编码但从不发送形状。如需完整边缘光标，请在目标机使用 x11vnc / TigerVNC / gnome-remote-desktop；UOS / 麒麟可安装 x11vnc 并配合 LightDM 认证实现登录前启动。

**银河麒麟 x11vnc 0.9.16 光标崩溃修复**：该版本在 `XFixesGetCursorImage()` 返回 NULL 时先解引用后判空会 SIGSEGV，导致 VNC 反复断链重连 /「消息处理失败」，UKUI 空白桌面区域尤易触发；UOS 自带 x11vnc 0.9.13 无此缺陷。Releases 附带的 `X11光标修复包/` 通过 `LD_PRELOAD` 拦截该函数（NULL 时替换为标准箭头，其余透传）在服务端根治崩溃，详见包内《使用说明.md》。

**VNC 的 SSH 隧道**：把流量转发到 SSH 登录主机的 `127.0.0.1:<会话端口>`，因此该主机须同时运行 SSH 与 VNC 服务（或 VNC 仅监听本机回环）；跨机目标请改用跳板机或直接在会话里填写目标地址。

---

## 辅助脚本

| 脚本 | 用途 |
|---|---|
| `scripts/cleanup.sh` | 分级卸载清理（1 仅程序 / 2 + 数据库 / 3 + 备份数据库），列出待删路径并需 `yes` 二次确认；运行 `bash scripts/cleanup.sh`。对应 Releases 中的 `清理脚本.sh` |
| `scripts/fix_x11vnc_cursor.sh` | 银河麒麟 x11vnc 0.9.16 光标崩溃修复：`apply` 安装兜底库并重启服务、`status` 查询状态、`revert` 回退；需 root。对应 Releases 中的 `X11光标修复包/` |
| `scripts/xfixes_guard.c` | `xfixes_guard.so` 的 C 源码，可自行编译：`gcc -O2 -fPIC -shared -Wall -o xfixes_guard.so xfixes_guard.c -ldl` |

---

## 源码结构

| 文件 | 说明 |
|---|---|
| `cursorutil.h` | 远程光标形状到 Qt 原生光标的映射（I-beam 等） |
| `session.*` | 会话模型、SQLite 存储、分组表、历史连接、凭据加密 |
| `dataio.*` | 1Remote JSON 导入导出、完整备份 / 恢复 |
| `dataexportdialog.*` | 导出会话单选 / 复选对话框 |
| `mainwindow.*` | 主窗口、自绘标题栏、会话树与分组、标签页右键、托盘、快速连接、PAM 校验 |
| `sessioneditor.*` | 新建 / 编辑 / 快速连接对话框 |
| `terminalwidget.*` | libvterm ANSI 终端渲染 |
| `sshwidget.*` | SSH 终端 + SFTP（libssh） |
| `sshtunnel.*` | VNC 的 libssh 本地端口转发 |
| `vncwidget.*` | VNC 画布、编码压缩与 SSH 隧道接入（libvncclient） |
| `rdpwidget.*` | RDP 画布、脏矩形增量渲染与光标同步（FreeRDP 2.3 GDI） |
| `launcher.*` | 早期快速启动器（已由「快速连接」取代，保留未启用） |

---

## 已知限制

- 终端滚动缓冲未实现回滚历史（仅当前屏幕）。
- Sunshine / Moonlight 串流未纳入：部分集显无 VA-API 视频驱动，只能 CPU 软解，延迟与占用均不理想。
- VNC 的 SSH 隧道仅转发到 SSH 登录主机本机回环，跨机目标请改用跳板机或直接填写目标地址。

---

## 许可证

本项目采用 **GPL-3.0-or-later** 许可证，详见 [LICENSE](LICENSE)。

第三方依赖及其许可证（以实际链接版本为准）：

| 依赖 | 许可证 |
|---|---|
| Qt5 | LGPL-3.0 / GPL-3.0 |
| FreeRDP 2.x | Apache-2.0 |
| libvncclient (libvncserver) | GPL-2.0-or-later |
| libssh | LGPL-2.1 |
| libvterm | MIT |
| OpenSSL | Apache-2.0 |

发行二进制包时请遵守各依赖的许可证与动态链接要求。

## 贡献

欢迎提交 Issue 与 Pull Request。提交前请确保：
- 不提交任何真实密码、内网 IP、主机名或会话数据
- 代码风格与现有源文件保持一致
- 在 `CHANGELOG.md` 记录变更
