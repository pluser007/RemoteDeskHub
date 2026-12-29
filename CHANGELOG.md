# Changelog

All notable changes to RemoteDeskHub are documented in this file.

> **Note**: The Chinese-language documentation is maintained on the [Gitee mirror](https://gitee.com/keyi-wong/remote-desk-hub).

## 1.0.5

- **RDP remote desktop scaling now server-follows-client**: the "Remote Desktop Scale" option (100~300%) sends an absolute `DesktopScaleFactor` (paired with `DeviceScaleFactor=100`), applied directly by the server instead of compounding onto the server's system scale (Win10 at 150% + choosing 150% yields an effective 150%, not 225%)
- **Resolution settings greyed out when "Adapt to Window Size" is checked**: checking it disables "Common Resolutions" and "Custom Resolution" (including their labels and the "x" separator); unchecking restores them; "Remote Desktop Scale" and "Color Depth" are unaffected
- **Middle-click / "Close Connection" closes a connection tab directly**: middle-clicking a connection tab or choosing "Close Connection" from its context menu closes it without confirmation; closing increments the connection generation and silences queued disconnect/error signals, so no "Reconnect / Close" prompt appears even if the tab is closed while still connecting (the exit confirmation dialog is preserved)
- Inherits all v1.0.4 features (below)

## 1.0.4

- **Local pointer restore & "Reconnect / Close" prompt on passive disconnect**: when a VNC/RDP session ends passively (error / session end), any hidden or stale remote cursor on the canvas is cleared and the local arrow is restored immediately, so the pointer no longer disappears over the remote desktop, tab bar or info bar; a prompt lets the user choose "Reconnect" (rebuilds the connection, including the SSH tunnel) or "Close" (closes the tab), with no background auto-reconnect; late signals from stale connections are isolated by generation
- **VNC keysym fixes**: control keys such as Backspace / Delete / Tab / Return / Escape prioritize keysym mapping over `text()`, fixing DEL and Backspace not reaching the remote host; adds keypad Delete, Menu, Super, CapsLock, NumLock etc.
- **RDP remote desktop scaling now server-follows-client**: the "Remote Desktop Scale" option (100~300%) sends an absolute `DesktopScaleFactor` (paired with `DeviceScaleFactor=100`), applied directly by the server instead of compounding onto the server's system scale
- **True maximize for custom title bar**: the `□` button and double-clicking the title bar truly maximize the window, locking it from being dragged while maximized
- **"Help → About" version now reads the application version** instead of a hardcoded string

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
