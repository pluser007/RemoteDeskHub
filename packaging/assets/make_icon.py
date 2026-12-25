#!/usr/bin/env python3
"""Generate remotedeskhub.png (256x256) with pure Python + zlib."""
import math
import struct
import zlib

W = H = 256
S = 2  # supersampling
WIDTH, HEIGHT = W * S, H * S


def clamp(v):
    return max(0, min(255, int(round(v))))


def dist(x, y, cx, cy):
    return math.hypot(x - cx, y - cy)


def rounded_rect(x, y, x0, y0, x1, y1, r):
    if x < x0 or x > x1 or y < y0 or y > y1:
        return False
    cx = min(max(x, x0 + r), x1 - r)
    cy = min(max(y, y0 + r), y1 - r)
    return dist(x, y, cx, cy) <= r


def seg_dist(x, y, ax, ay, bx, by):
    dx, dy = bx - ax, by - ay
    l2 = dx * dx + dy * dy
    t = max(0.0, min(1.0, ((x - ax) * dx + (y - ay) * dy) / l2))
    return dist(x, y, ax + t * dx, ay + t * dy)


def blend(dst, src, a):
    return tuple(clamp(dst[i] * (1 - a) + src[i] * a) for i in range(3))


def render(px, py):
    # background transparent
    col = None
    # rounded square gradient
    if rounded_rect(px, py, 8 * S, 8 * S, 248 * S, 248 * S, 52 * S):
        t = (px - 8 * S) / (240 * S) * 0.5 + (py - 8 * S) / (240 * S) * 0.5
        col = blend((47, 107, 255), (20, 54, 140), t)
    if col is None:
        return (0, 0, 0, 0)
    # spokes
    lw = 6 * S
    spokes = [((128 * S, 128 * S), (72 * S, 76 * S)),
              ((128 * S, 128 * S), (184 * S, 76 * S)),
              ((128 * S, 128 * S), (128 * S, 188 * S))]
    for (ax, ay), (bx, by) in spokes:
        if seg_dist(px, py, ax, ay, bx, by) <= lw:
            col = (255, 255, 255)
    # outer nodes
    for cx, cy in [(72 * S, 76 * S), (184 * S, 76 * S), (128 * S, 188 * S)]:
        d = dist(px, py, cx, cy)
        if d <= 20 * S:
            col = (127, 212, 255)
        if 17 * S <= d <= 23 * S:
            col = (255, 255, 255)
    # center hub
    if dist(px, py, 128 * S, 128 * S) <= 28 * S:
        col = (255, 255, 255)
    if dist(px, py, 128 * S, 128 * S) <= 12 * S:
        col = (47, 107, 255)
    return (col[0], col[1], col[2], 255)


rows = []
for y in range(H):
    row = bytearray([0])
    for x in range(W):
        acc = [0, 0, 0, 0]
        for sy in range(S):
            for sx in range(S):
                r, g, b, a = render(x * S + sx + 0.5, y * S + sy + 0.5)
                acc[0] += r * a
                acc[1] += g * a
                acc[2] += b * a
                acc[3] += a
        n = S * S
        a = acc[3] // n
        if a:
            row.extend([acc[0] // acc[3], acc[1] // acc[3], acc[2] // acc[3], a])
        else:
            row.extend([0, 0, 0, 0])
    rows.append(bytes(row))
raw = b"".join(rows)


def chunk(tag, data):
    return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xffffffff)


png = (b"\x89PNG\r\n\x1a\n"
       + chunk(b"IHDR", struct.pack(">IIBBBBB", W, H, 8, 6, 0, 0, 0))
       + chunk(b"IDAT", zlib.compress(raw, 9))
       + chunk(b"IEND", b""))
out = __file__.replace("make_icon.py", "remotedeskhub.png")
with open(out, "wb") as f:
    f.write(png)
print("icon written", out, len(png), "bytes")
