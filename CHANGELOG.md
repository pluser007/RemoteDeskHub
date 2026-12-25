# Changelog

All notable changes to RemoteDeskHub are documented in this file.

## 1.0.3

- **VNC 鼠标指针模式**：默认改为「本地光标」（服务端经 CursorShapeUpdates 发送光标形状、客户端本地绘制，不依赖服务端合成），可选「服务器光标」「同时显示两者」；新建/导入/升级旧会话均自动迁移为本地光标（仅一次，之后手动选择不被覆盖）；连接中断自动重连（最多 6 次、间隔 4 秒）
- **光标形状映射**：新增 `cursorutil.h`，将 I-beam 等特殊光标映射到 Qt 原生形状，其余保留服务端精确位图
- **银河麒麟 x11vnc 0.9.16 光标崩溃服务端修复包**：附带 `X11光标修复包/`（`xfixes_guard.so` + `fix_x11vnc_cursor.sh`），通过 LD_PRELOAD 拦截 `XFixesGetCursorImage()` 返回 NULL 时的解引用崩溃，兼顾稳定与精确光标形状；UOS 0.9.13 无需安装
- **分级清理脚本**：`清理脚本.sh` 支持三级清理（仅程序 / + 数据库 / + 备份），列出待删路径并二次确认
- 随包提供 `使用说明.md`、`安装说明.md`

## 1.0.2

- 统一快捷键为 Alt+Q（Alt+M 在 UKUI/KWin 下被系统占用）
- 主窗口、会话树与分组管理、标签页右键、托盘与快速连接
- 导出 / 备份前通过 PAM 验证当前系统用户密码
- SSH（libssh + libvterm 内嵌终端 + SFTP 文件面板）
- VNC（libvncclient 画布、光标同步、编码压缩选项、SSH 隧道加密）
- RDP（FreeRDP 2.3 GDI 画布、脏矩形增量刷新、光标同步、显示模式面板）
- 1Remote JSON 导入导出、整体备份 / 恢复、凭据 AES-256-CBC 加密存储
- 提供 loongarch64 / amd64 / arm64 三个架构的 deb 打包脚本
