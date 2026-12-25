#!/usr/bin/env python3
"""Download arm64 .deb packages from Kylin 10.1 archives."""
import gzip
import os
import subprocess
import sys

BASE = os.path.dirname(os.path.abspath(__file__))
URL = "http://archive.kylinos.cn/kylin/KYLIN-ALL/"
INDEXES = [
    ("10.1-2203-updates", "main"),
    ("10.1-2203-updates", "universe"),
    ("10.1", "main"),
    ("10.1", "universe"),
]

PKGS = [
    "qtbase5-dev", "qt5-qmake", "qtbase5-dev-tools",
    "freerdp2-dev", "libwinpr2-dev", "libvncserver-dev", "libssh-dev",
    "libvterm-dev", "libssl-dev", "zlib1g-dev", "libsasl2-dev", "pkg-config",
    "libqt5widgets5", "libqt5gui5", "libqt5core5a", "libqt5network5",
    "libqt5sql5", "libqt5sql5-sqlite", "libqt5dbus5", "libqt5printsupport5",
    "libfreerdp2-2", "libwinpr2-2", "libvncclient1", "libssh-4",
    "libvterm0", "libssl1.1", "libcrypto1.1", "zlib1g", "libsasl2-2",
    "libgl1", "libglx0", "libgldispatch0", "libx11-6", "libxext6",
    "libxrender1", "libxcb1", "libxcb-shm0", "libxcb-render0",
    "libglib2.0-0", "libfontconfig1", "libfreetype6", "libpng16-16",
    "libjpeg-turbo8", "libicu66", "libpcre2-16-0", "libdouble-conversion3",
    "libdbus-1-3", "libsystemd0", "libgcrypt20", "libgnutls30",
    "libgssapi-krb5-2", "libkrb5-3", "libk5crypto3", "libcom-err2",
    "libkeyutils1", "liblzma5", "liblz4-1", "libp11-kit0", "libtasn1-6",
    "libnettle7", "libhogweed5", "libgmp10", "libffi7", "libidn2-0",
    "libunistring2", "libpcre3", "libexpat1", "libgraphite2-3",
    "libharfbuzz0b", "libpixman-1-0", "libcairo2", "liblzo2-2",
    "libjpeg8", "libxkbfile1", "libxml2", "libsqlite3-0",
    "libstdc++6", "libgcc-s1", "libc6", "libatomic1",
    "libgpg-error0", "libkrb5support0", "libglvnd0",
    "libuuid1", "libxau6", "libxdmcp6", "libbsd0", "libmd0",
]


def parse(gzpath):
    out = {}
    with gzip.open(gzpath, "rt", encoding="utf-8", errors="replace") as f:
        cur = {}
        for line in f:
            line = line.rstrip("\n")
            if not line:
                name = cur.get("Package")
                if name and name not in out:
                    out[name] = cur
                cur = {}
            elif ":" in line and not line.startswith(" "):
                k, v = line.split(":", 1)
                cur[k.strip()] = v.strip()
    return out


def main():
    catalog = {}
    for suite, comp in INDEXES:
        fn = "arm64-%s-%s.gz" % (suite, comp)
        path = os.path.join(BASE, fn)
        if not os.path.exists(path):
            print("missing index", fn, file=sys.stderr)
            continue
        for name, rec in parse(path).items():
            if name not in catalog:
                rec["_suite"] = suite
                catalog[name] = rec

    outdir = os.path.join(BASE, "debs-arm64")
    os.makedirs(outdir, exist_ok=True)
    missing = []
    for name in PKGS:
        rec = catalog.get(name)
        if not rec:
            missing.append(name)
            continue
        fn = os.path.basename(rec["Filename"])
        dest = os.path.join(outdir, fn)
        if os.path.exists(dest) and os.path.getsize(dest) == int(rec["Size"]):
            continue
        url = URL + rec["Filename"]
        print("GET", name, rec["Version"], rec["_suite"], flush=True)
        r = subprocess.run(["curl", "-fsSL", "-o", dest, url])
        if r.returncode != 0:
            print("FAILED", url, file=sys.stderr)
            if os.path.exists(dest):
                os.remove(dest)
            missing.append(name)
    print("MISSING:", ", ".join(missing) if missing else "none")


if __name__ == "__main__":
    main()
