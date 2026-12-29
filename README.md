# RemoteDeskHub (v1.0.5)

An integrated remote maintenance client for China's domestic ("Xinchuang") platforms, including **LoongArch64 / UOS Desktop 20**, **Hygon C86 / Kylin V10 SP1**, and **ARM64 / Kylin V10 SP1**. Inspired by 1Remote's workflow, it manages **SSH / VNC / RDP** sessions in a single application, with session grouping, 1Remote data import/export, full backup & restore, and encrypted credential storage.

> **Motivation**: The built-in remote desktop client on Loongson laptops freezes during RDP sessions, so this tool was written from scratch for daily use.

[Chinese documentation (Gitee mirror)](https://gitee.com/keyi-wong/remote-desk-hub)

---

## Features

- **Unified management**: grouped session tree, search & filter, tags/notes, multi-session tabs, system tray, Alt+Q quick connect
- **Credential security**: AES-256-CBC encrypted credentials in SQLite (key derived from `/etc/machine-id` + user home directory + a fixed public salt, unique per machine); export and backup require PAM verification of the current system user's password
- **Data migration**: import/export 1Remote-compatible JSON (deduplicated by "name + protocol + host + port", skip or overwrite); full backup/restore including groups, tags, credentials and all protocol options, with automatic snapshot before restore
- **SSH**: libssh + libvterm embedded ANSI color terminal (UTF-8, arrow/function keys), SFTP file panel (list/upload/download/delete, sort by name/size/type)
- **VNC**: libvncclient embedded canvas, keyboard/mouse forwarding, cursor shape sync (v1.0.3 defaults to "Local Cursor", with "Server Cursor" and "Show Both" options), UltraVNC-style encoding/compression/quality options; built-in **SSH tunnel encryption** (libssh local loopback port forwarding, auto-released on disconnect); v1.0.4 restores the local pointer immediately on passive disconnect and shows a "Reconnect / Close" prompt (no background auto-reconnect), with fixed Backspace / Delete / Tab / Return / Escape keysym mapping
- **RDP**: FreeRDP 2.3 GDI embedded canvas, resolution presets, remote desktop scaling (server follows the client's absolute scale value, no compounding; resolution settings are greyed out when "Adapt to Window Size" is checked), true fullscreen, dirty-rectangle incremental refresh, cursor shape sync
- **Display modes**: independent "1:1 native", "Fit to Window", "Fullscreen" buttons for both VNC and RDP; in true fullscreen, hover over the top 4% height / center 30% width region for 0.5s to reveal the display-mode panel

---

## Quick Start

| Action | How |
|---|---|
| Launch | Start Menu → "RemoteDeskHub", or run `RemoteDeskHub` in a terminal |
| Quick connect | **Alt+Q**, or Menu "Quick Connect" / tray menu |
| New session | "Session → New Session" or `Ctrl+N` |
| Connect | Double-click a session tree node, or right-click → "Connect" |
| Hide to tray | Title bar `↓` button (the app keeps running in the tray) |
| Restore window | Double-click the tray icon, or right-click tray → "Show Main Window" |

> The shortcut is unified as **Alt+Q** (Alt+M is globally grabbed by UKUI/KWin for "cycle maximized/fullscreen windows").

---

## Installation

### Option 1: deb package (recommended)

Download the `.deb` for your architecture and accompanying files from this repository's **Releases (v1.0.5)**:

| Architecture | Target platform |
|---|---|
| `loongarch64` | Loongson 3A6000 etc. + UOS Desktop 20 |
| `amd64` | Hygon C86 / x86_64 + Kylin V10 SP1 |
| `arm64` | Phytium / Kunpeng / Rockchip etc. + Kylin V10 SP1 |

```bash
sudo dpkg -i remotedeskhub_1.0.5-1_<arch>_<platform>.deb
# If dependencies are missing
sudo apt install -f
```

Installation creates `/usr/bin/RemoteDeskHub`, a desktop entry and icon. Session data lives at `~/.local/share/RemoteDeskHub/RemoteDeskHub/sessions.db`; on first launch it automatically migrates sessions and snapshots from the legacy `~/.local/share/RemoteHub/RemoteHub/`, keeping the credential encryption key unchanged. v1.0.3 performs a one-time migration of the old "Server Cursor" default to "Local Cursor" (only once; later manual choices are not overridden).

Releases also include `X11-cursor-fix-pack.zip` (server-side cursor crash fix for Kylin's x11vnc 0.9.16), `cleanup.sh`, `user-guide.md` and `install-guide.md` — see "Helper Scripts" below and the bundled guides.

### Option 2: Build from source (natively on the target machine)

Dependencies:

```bash
sudo apt install qtbase5-dev qt5-qmake freerdp2-dev libvncserver-dev \
                 libssh-dev libvterm-dev libssl-dev zlib1g-dev
```

Build:

```bash
qmake RemoteDeskHub.pro
make -j4
cp RemoteDeskHub ~/bin/RemoteDeskHub
```

> On some UOS systems `/usr/bin/qmake` points to a broken Qt4; use the Qt5 path explicitly, e.g. `/usr/lib/loongarch64-linux-gnu/qt5/bin/qmake`.
> The source supports two flavors of libvterm: the `VTERM_COLOR_IS_RGB` macro distinguishes Kylin 0.1.2's tagged union from UOS 0~bzr718's RGB struct; `LIBS` includes `-lz -ldl` for compatibility with Kylin's FreeRDP 2.2 / libssh static libraries.

### Build the deb package

```bash
cd packaging
python3 make_deb.py <arch> <path-to-binary> <out.deb>
```

`packaging/fetch_arm64.py` and `packaging/assets/make_icon.py` are helper scripts for cross-compilation dependency setup and icon generation; regular users do not need them.

---

## Sessions & Groups

- **Quick connect**: no need to fill in name/group/tags; "Connect" does not save to the database, while "Save & Connect" stores the session under the current host IP as its name; both append to "History" (last 10 entries, including password snapshots, clearable with one click)
- **Right-click on a connected tab**: Reconnect / Save Connection / Close Connection; middle-clicking a connection tab or choosing "Close Connection" closes it directly (no confirmation and no passive-disconnect prompt; the exit confirmation dialog is preserved)
- **Group management**: create, rename, delete groups (deleting moves sessions in the group to "Default" rather than deleting them; "Default" cannot be deleted)
- **Import/export**: 1Remote JSON import/export, full backup/restore (automatically saves a snapshot of current data to `auto-backups/` before restore)

> Security note: 1Remote JSON and backup files contain plaintext passwords — handle with care and do not share them.

---

## Protocol Notes

**VNC mouse pointer modes (v1.0.3 defaults to "Local Cursor")**: the session option "Mouse Pointer" offers three modes — ① "Local Cursor (default, hides server-drawn cursor)": the server sends cursor shapes (XCursor / RichCursor), synced via `GotCursorShape` to the local canvas and mapped to native shapes, without relying on the server to composite the cursor into the framebuffer; ② "Server Cursor (hides local cursor)": x11vnc draws the real X11 cursor into the framebuffer and the local arrow is hidden; ③ "Show Both". **v1.0.4**: on passive disconnect (error / session end), the local pointer is restored immediately so it never disappears over the remote canvas, tab bar or info bar; a "Reconnect / Close" prompt lets the user decide (no background auto-reconnect), and late signals from stale connections are isolated by generation.

**VNC server requirement**: GNOME Vino 3.22 has an upstream WONTFIX bug (Bug 727411) — it advertises cursor pseudo-encodings but never sends shapes. For full edge cursors, use x11vnc / TigerVNC / gnome-remote-desktop on the target machine; on UOS / Kylin you can install x11vnc with LightDM authentication for pre-login startup.

**Kylin x11vnc 0.9.16 cursor crash fix**: this version dereferences the result of `XFixesGetCursorImage()` before checking for NULL, causing SIGSEGV and repeated VNC disconnect/reconnect or "message processing failed" errors (especially over blank UKUI desktop areas); UOS's bundled x11vnc 0.9.13 is unaffected. The bundled `X11-cursor-fix-pack.zip` uses `LD_PRELOAD` to intercept that function (substituting a standard arrow on NULL, passing everything else through), fixing the crash server-side while preserving exact cursor shapes; see its README for details.

**VNC over SSH tunnel**: forwards traffic to `127.0.0.1:<session port>` on the SSH login host, so that host must run both SSH and VNC services (or VNC must listen only on loopback); for cross-machine targets, use a jump host or enter the target address directly in the session.

---

## Helper Scripts

| Script | Purpose |
|---|---|
| `scripts/cleanup.sh` | Tiered uninstall cleanup (1 = program only / 2 = + database / 3 = + backup database), lists paths to be removed and requires `yes` confirmation; run `bash scripts/cleanup.sh`. Corresponds to `cleanup.sh` in Releases |
| `scripts/fix_x11vnc_cursor.sh` | Kylin x11vnc 0.9.16 cursor crash fix: `apply` installs the guard library and restarts the service, `status` queries state, `revert` rolls back; requires root. Corresponds to `X11-cursor-fix-pack.zip` in Releases |
| `scripts/xfixes_guard.c` | C source of `xfixes_guard.so`, buildable with: `gcc -O2 -fPIC -shared -Wall -o xfixes_guard.so xfixes_guard.c -ldl` |

---

## Source Layout

| File | Description |
|---|---|
| `cursorutil.h` | Mapping of remote cursor shapes to native Qt cursors (I-beam etc.) |
| `session.*` | Session model, SQLite storage, group table, connection history, credential encryption |
| `dataio.*` | 1Remote JSON import/export, full backup/restore |
| `dataexportdialog.*` | Single/multi-select export dialog |
| `mainwindow.*` | Main window, custom title bar, session tree & groups, tab context menu, tray, quick connect, PAM verification |
| `sessioneditor.*` | New / edit / quick-connect dialog |
| `terminalwidget.*` | libvterm ANSI terminal rendering |
| `sshwidget.*` | SSH terminal + SFTP (libssh) |
| `sshtunnel.*` | libssh local port forwarding for VNC |
| `vncwidget.*` | VNC canvas, encoding/compression and SSH tunnel integration (libvncclient) |
| `rdpwidget.*` | RDP canvas, dirty-rectangle incremental rendering and cursor sync (FreeRDP 2.3 GDI) |
| `launcher.*` | Early quick-launcher (superseded by "Quick Connect", kept disabled) |

---

## Known Limitations

- Terminal scrollback history is not implemented (current screen only).
- Sunshine / Moonlight streaming is not included: some integrated GPUs lack VA-API video drivers, so CPU software decoding gives poor latency and high usage.
- VNC's SSH tunnel only forwards to the SSH login host's loopback; for cross-machine targets, use a jump host or enter the target address directly.

---

## License

This project is licensed under **GPL-3.0-or-later**, see [LICENSE](LICENSE).

Third-party dependencies and their licenses (subject to the actually linked versions):

| Dependency | License |
|---|---|
| Qt5 | LGPL-3.0 / GPL-3.0 |
| FreeRDP 2.x | Apache-2.0 |
| libvncclient (libvncserver) | GPL-2.0-or-later |
| libssh | LGPL-2.1 |
| libvterm | MIT |
| OpenSSL | Apache-2.0 |

When distributing binary packages, comply with each dependency's license and dynamic-linking requirements.

## Contributing

Issues and Pull Requests are welcome. Before submitting, please ensure:
- No real passwords, internal IPs, hostnames or session data are committed
- Code style matches the existing source files
- Changes are recorded in `CHANGELOG.md`
