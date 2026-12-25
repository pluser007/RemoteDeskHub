# Changelog

All notable changes to RemoteDeskHub are documented in this file.

> **Note**: The Chinese-language documentation is maintained on the [Gitee mirror](https://gitee.com/keyi-wong/remote-desk-hub).

## 1.0.3

- **VNC mouse pointer modes**: default changed to "Local Cursor" (cursor shape sent via CursorShapeUpdates and drawn locally by the client, without relying on server-side compositing); optional "Server Cursor" and "Show Both"; new/imported/upgraded legacy sessions are automatically migrated to Local Cursor once (manual choices afterwards are preserved); automatic reconnect on disconnect (up to 6 attempts, 4s interval)
- **Cursor shape mapping**: added `cursorutil.h` to map special cursors such as I-beam to native Qt shapes, keeping exact bitmaps for the rest
- **Kylin x11vnc 0.9.16 cursor crash server-side fix**: bundled `X11-cursor-fix-pack.zip` (`xfixes_guard.so` + `fix_x11vnc_cursor.sh`) intercepts `XFixesGetCursorImage()` returning NULL via `LD_PRELOAD` to prevent the NULL-dereference crash, combining stability with exact cursor shapes; UOS 0.9.13 does not need it
- **Tiered cleanup script**: `cleanup.sh` supports three levels (program only / + database / + backups), lists paths to be removed and asks for confirmation
- Bundled `user-guide.md` and `install-guide.md`

## 1.0.2

- Unified shortcut to Alt+Q (Alt+M is grabbed by UKUI/KWin)
- Main window, session tree & group management, tab context menu, system tray and quick connect
- PAM verification of the current system user's password before export / backup
- SSH (libssh + libvterm embedded terminal + SFTP file panel)
- VNC (libvncclient canvas, cursor sync, encoding/compression options, SSH tunnel encryption)
- RDP (FreeRDP 2.3 GDI canvas, dirty-rectangle incremental refresh, cursor sync, display mode panel)
- 1Remote JSON import/export, full backup/restore, AES-256-CBC encrypted credential storage
- deb packaging scripts for loongarch64 / amd64 / arm64
