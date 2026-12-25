#!/usr/bin/env python3
"""Build a Debian package for RemoteDeskHub (UOS / Kylin)."""
import argparse
import hashlib
import os
import shutil
import stat
import subprocess
import tarfile
import io

BASE = os.path.dirname(os.path.abspath(__file__))
ASSETS = os.path.join(BASE, "assets")
VERSION = "1.0.2"
REVISION = "1"
MAINTAINER = "Keyi Wong <keyi-wong@users.noreply.gitee.com>"


def md5sums(root):
    lines = []
    for dirpath, _, filenames in os.walk(root):
        for fn in filenames:
            full = os.path.join(dirpath, fn)
            rel = os.path.relpath(full, root)
            with open(full, "rb") as f:
                lines.append("%s  %s" % (hashlib.md5(f.read()).hexdigest(), rel))
    return "\n".join(sorted(lines)) + "\n"


def tar_of(root, compress="gz"):
    buf = io.BytesIO()
    mode = "w:gz" if compress == "gz" else "w"
    with tarfile.open(fileobj=buf, mode=mode, format=tarfile.GNU_FORMAT) as tf:
        seen_dirs = set()
        for dirpath, dirnames, filenames in os.walk(root):
            dirnames.sort()
            rel_dir = os.path.relpath(dirpath, root)
            if rel_dir != "." and rel_dir not in seen_dirs:
                dinfo = tf.gettarinfo(dirpath, arcname=rel_dir)
                dinfo.type = tarfile.DIRTYPE
                dinfo.uid = dinfo.gid = 0
                dinfo.uname = dinfo.gname = "root"
                dinfo.mode = stat.S_IMODE(os.stat(dirpath).st_mode)
                tf.addfile(dinfo)
                seen_dirs.add(rel_dir)
            for fn in sorted(filenames):
                full = os.path.join(dirpath, fn)
                rel = os.path.relpath(full, root)
                info = tf.gettarinfo(full, arcname=rel)
                info.uid = info.gid = 0
                info.uname = info.gname = "root"
                st = os.stat(full)
                info.mode = stat.S_IMODE(st.st_mode)
                with open(full, "rb") as f:
                    tf.addfile(info, f)
    return buf.getvalue()


def build(arch, binary, out, extra_depends="", readme=None):
    staging = os.path.join(BASE, "staging-" + arch)
    if os.path.exists(staging):
        shutil.rmtree(staging)
    deb = os.path.join(staging, "DEBIAN")
    os.makedirs(deb)

    # payload
    os.makedirs(os.path.join(staging, "usr/bin"))
    os.makedirs(os.path.join(staging, "usr/share/applications"))
    os.makedirs(os.path.join(staging, "usr/share/icons/hicolor/256x256/apps"))
    os.makedirs(os.path.join(staging, "usr/share/doc/remotedeskhub"))

    shutil.copy(binary, os.path.join(staging, "usr/bin/RemoteDeskHub"))
    os.chmod(os.path.join(staging, "usr/bin/RemoteDeskHub"), 0o755)
    shutil.copy(os.path.join(ASSETS, "remotedeskhub.png"),
                os.path.join(staging, "usr/share/icons/hicolor/256x256/apps/remotedeskhub.png"))
    readme = readme or os.path.join(BASE, "..", "README.md")
    shutil.copy(readme, os.path.join(staging, "usr/share/doc/remotedeskhub/README.md"))

    desktop = """[Desktop Entry]
Type=Application
Name=RemoteDeskHub
Name[zh_CN]=RemoteDeskHub 远程连接中心
GenericName=Remote Connection Manager
GenericName[zh_CN]=远程连接管理工具
Comment=Integrated RDP / VNC / SSH client
Comment[zh_CN]=集成 RDP / VNC / SSH 的远程连接管理工具
Exec=/usr/bin/RemoteDeskHub
Icon=remotedeskhub
Terminal=false
Categories=Network;RemoteAccess;
StartupNotify=true
"""
    with open(os.path.join(staging, "usr/share/applications/remotedeskhub.desktop"), "w", encoding="utf-8") as f:
        f.write(desktop)

    copyright = """Format: https://www.debian.org/doc/packaging-manuals/copyright-format/1.0/
Upstream-Name: RemoteDeskHub
Source: https://gitee.com/keyi-wong/remote-desk-hub

Files: *
Copyright: 2026 RemoteDeskHub Contributors
License: GPL-3+
 This program is free software: you can redistribute it and/or modify
 it under the terms of the GNU General Public License as published by
 the Free Software Foundation, either version 3 of the License, or
 (at your option) any later version.
 .
 This program is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 GNU General Public License for more details.
 .
 You should have received a copy of the GNU General Public License
 along with this program. If not, see <https://www.gnu.org/licenses/>.
"""
    with open(os.path.join(staging, "usr/share/doc/remotedeskhub/copyright"), "w", encoding="utf-8") as f:
        f.write(copyright)

    depends = ("libqt5widgets5, libqt5gui5, libqt5core5a, libqt5network5, "
               "libqt5sql5, libqt5sql5-sqlite, libfreerdp2-2, libwinpr2-2, "
               "libvncclient1, libssh-4, libssl1.1, zlib1g")
    if extra_depends:
        depends += ", " + extra_depends

    control = """Package: remotedeskhub
Version: %s-%s
Section: net
Priority: optional
Architecture: %s
Depends: %s
Maintainer: %s
Description: RemoteDeskHub - Integrated Remote Connection Manager
 Unified client supporting RDP, VNC and SSH with session management,
 1Remote JSON import/export and encrypted credential storage.
 .
 RemoteDeskHub 远程连接中心：集成 RDP / VNC / SSH 的远程维护客户端，
 支持会话分组、1Remote 数据导入导出、整体备份恢复与凭据加密。
""" % (VERSION, REVISION, arch, depends, MAINTAINER)
    with open(os.path.join(deb, "control"), "w", encoding="utf-8") as f:
        f.write(control)

    postinst = """#!/bin/sh
set -e
if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database /usr/share/applications >/dev/null 2>&1 || true
fi
if command -v gtk-update-icon-cache >/dev/null 2>&1; then
    gtk-update-icon-cache -q -f -t /usr/share/icons/hicolor >/dev/null 2>&1 || true
fi
exit 0
"""
    with open(os.path.join(deb, "postinst"), "w", encoding="utf-8") as f:
        f.write(postinst)
    os.chmod(os.path.join(deb, "postinst"), 0o755)

    # md5sums over data files only
    data_files = []
    for dirpath, _, filenames in os.walk(staging):
        if dirpath.startswith(deb):
            continue
        for fn in filenames:
            full = os.path.join(dirpath, fn)
            data_files.append("%s  %s" % (hashlib.md5(open(full, "rb").read()).hexdigest(),
                                          os.path.relpath(full, staging)))
    with open(os.path.join(deb, "md5sums"), "w", encoding="utf-8") as f:
        f.write("\n".join(sorted(data_files)) + "\n")

    # ar archive: debian-binary, control.tar.gz, data.tar.gz
    out = os.path.abspath(out)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    ctrl_dir = os.path.join(BASE, "ctrl-" + arch)
    data_dir = os.path.join(BASE, "data-" + arch)
    for d in (ctrl_dir, data_dir):
        if os.path.exists(d):
            shutil.rmtree(d)
    shutil.copytree(deb, ctrl_dir)
    for item in os.listdir(staging):
        if item != "DEBIAN":
            shutil.copytree(os.path.join(staging, item), os.path.join(data_dir, item))

    with open(out, "wb") as f:
        f.write(b"!<arch>\n")
        members = [("debian-binary", b"2.0\n"),
                   ("control.tar.gz", tar_of(ctrl_dir, "gz")),
                   ("data.tar.gz", tar_of(data_dir, "gz"))]
        for name, payload in members:
            hdr = ("%-16s%-12d%-6d%-6d%-8o%-10d`\n" %
                   (name, 0, 0, 0, 0o100644, len(payload))).encode("ascii")
            f.write(hdr)
            f.write(payload)
            if len(payload) % 2:
                f.write(b"\n")
    print("Built %s (%d bytes)" % (out, os.path.getsize(out)))


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("arch")
    p.add_argument("binary")
    p.add_argument("out")
    p.add_argument("--extra-depends", default="")
    p.add_argument("--readme", default=None)
    a = p.parse_args()
    build(a.arch, a.binary, a.out, a.extra_depends, a.readme)
