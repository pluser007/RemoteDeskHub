# Changelog

All notable changes to RemoteDeskHub are documented in this file.

## 1.0.2

- 统一快捷键为 Alt+Q（Alt+M 在 UKUI/KWin 下被系统占用）
- 主窗口、会话树与分组管理、标签页右键、托盘与快速连接
- 导出 / 备份前通过 PAM 验证当前系统用户密码
- SSH（libssh + libvterm 内嵌终端 + SFTP 文件面板）
- VNC（libvncclient 画布、光标同步、编码压缩选项、SSH 隧道加密）
- RDP（FreeRDP 2.3 GDI 画布、脏矩形增量刷新、光标同步、显示模式面板）
- 1Remote JSON 导入导出、整体备份 / 恢复、凭据 AES-256-CBC 加密存储
- 提供 loongarch64 / amd64 / arm64 三个架构的 deb 打包脚本
