#ifndef CURSORUTIL_H
#define CURSORUTIL_H

#include <QImage>
#include <QColor>
#include <Qt>
#include <climits>
#include <cstdint>

// Only ONE remote cursor shape needs mapping to a Qt native shape: the text
// I-beam. A 1-2 px vertical stroke with small serifs renders unreliably as a
// custom XFixes/Xcursor pixmap on some X11 setups (it can be ignored, leaving
// the previous arrow/border cursor on screen), while Qt::IBeamCursor is crisp.
//
// Every other shape (vertical/horizontal resize arrows, crosshairs, arrows,
// hands, ...) MUST keep the server's exact bitmap. Trying to classify resize
// arrows by geometric thresholds is inherently fragile across DPI scaling and
// cursor themes: a Windows SizeNS arrow and a serifed Windows I-beam share the
// same "thin vertical core + end blocks" silhouette, so guessing caused SizeNS
// to be rendered as an I-beam while a real I-beam fell through unchanged.
//
// Returns true and fills `shape` (= Qt::IBeamCursor) only for a confident
// text-selection I-beam; returns false otherwise (caller installs the bitmap).
inline bool nativeCursorShape(const QImage &img, Qt::CursorShape &shape)
{
    if (img.isNull()) return false;
    const int w = img.width(), h = img.height();
    int minX = w, minY = h, maxX = -1, maxY = -1;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            if (((img.pixel(x, y) >> 24) & 0xff) >= 128) {
                if (x < minX) minX = x;
                if (x > maxX) maxX = x;
                if (y < minY) minY = y;
                if (y > maxY) maxY = y;
            }
        }
    }
    if (maxX < 0) return false;
    const int bw = maxX - minX + 1;
    const int bh = maxY - minY + 1;
    if (bh < 8 || bw > 28 || bh < bw * 0.9) return false;

    // Per-row opaque span (first/last opaque x) within the tight bbox.
    int *rowLo = new int[bh];
    int *rowHi = new int[bh];
    int *span = new int[bh];
    for (int y = 0; y < bh; ++y) {
        int lo = bw, hi = -1;
        for (int x = minX; x <= maxX; ++x) {
            if (((img.pixel(x, minY + y) >> 24) & 0xff) >= 128) {
                const int rx = x - minX;
                if (rx < lo) lo = rx;
                if (rx > hi) hi = rx;
            }
        }
        rowLo[y] = lo;
        rowHi[y] = hi;
        span[y] = (hi >= 0) ? (hi - lo + 1) : 0;
    }

    const int midLo = bh / 3, midHi = bh - bh / 3;
    int thinRows = 0, midWideRows = 0;
    // Longest contiguous run of narrow rows = the vertical stem. A triangular
    // arrow head's 1-2 px tip must NOT be mistaken for the stem.
    int bestLen = 0, bestStart = 0, bestEnd = -1;
    int curLen = 0, curStart = 0;
    for (int y = 0; y < bh; ++y) {
        const int s = span[y] ? span[y] : 999;
        const bool isMiddle = (y >= midLo && y < midHi);
        if (s <= 4) {
            ++thinRows;
            if (curLen == 0) curStart = y;
            ++curLen;
            if (curLen > bestLen) { bestLen = curLen; bestStart = curStart; bestEnd = y; }
        } else {
            curLen = 0;
            if (isMiddle && s >= bw * 0.6) ++midWideRows;
        }
    }
    const int coreRows = bestLen;
    const int firstThin = bestStart;
    const int lastThin = bestEnd;

    // Decisive I-beam vs vertical resize arrow (SizeNS) distinction:
    // A triangular arrow head's width RAMPS gradually across consecutive
    // scanlines (Windows SizeNS: 1,3,5,7,9,9 then a 3px stem then 9,9,7,5,3,1),
    // whereas an I-beam's serif is a rectangular end block of CONSTANT width
    // (e.g. a single 13px "###.###" row above/below a 1px stem).
    // Counting monotonic >=2px width-change steps in each end zone captures
    // this structural difference without fragile absolute-width thresholds
    // (the old topMax>=10 check missed SizeNS whose triangular head is only 9px).
    auto rampSteps = [&](int from, int to) -> int {
        int prev = -1, best = 0, cur = 0, dir = 0;
        for (int y = from; y < to; ++y) {
            const int s = span[y];
            if (!s) { prev = -1; cur = 0; dir = 0; continue; }
            if (prev >= 0) {
                const int d = s - prev;
                const int nd = (d >= 2) ? 1 : (d <= -2) ? -1 : 0;
                if (nd != 0 && (dir == 0 || nd == dir)) {
                    dir = nd; ++cur; if (cur > best) best = cur;
                } else if (nd == 0) {
                    if (dir != 0) { cur = 0; dir = 0; }
                } else { dir = nd; cur = 1; if (cur > best) best = cur; }
            }
            prev = s;
        }
        return best;
    };
    auto endMax = [&](int from, int to) -> int {
        int m = 0;
        for (int y = from; y < to; ++y) if (span[y] > m) m = span[y];
        return m;
    };
    const int topRamp = (firstThin > 0) ? rampSteps(0, firstThin) : 0;
    const int botRamp = (lastThin >= 0 && lastThin + 1 < bh)
                        ? rampSteps(lastThin + 1, bh) : 0;
    const int topMax = (firstThin > 0) ? endMax(0, firstThin) : 0;
    const int botMax = (lastThin >= 0 && lastThin + 1 < bh)
                       ? endMax(lastThin + 1, bh) : 0;
    const bool triangularEnd = (topRamp >= 3 || botRamp >= 3) ||
                               (topRamp >= 2 && topMax >= 8) ||
                               (botRamp >= 2 && botMax >= 8);

    // An I-beam has a long narrow vertical stem, NO wide bar across its
    // middle, rectangular serifs at BOTH ends (a top/bottom "T" cursor has
    // only one wide end block), and no triangular arrow heads.
    const bool bothSerifs = (topMax >= 5 && botMax >= 5);
    const bool ok = (thinRows * 10 >= bh * 3) &&
                    (coreRows >= 3) &&
                    (midWideRows <= 1) &&
                    bothSerifs &&
                    !triangularEnd;
    delete[] rowLo;
    delete[] rowHi;
    delete[] span;
    if (ok) {
        shape = Qt::IBeamCursor;
        return true;
    }
    return false;
}

// Convenience wrapper for the text-selection shape specifically.
inline bool looksLikeIBeam(const QImage &img)
{
    Qt::CursorShape shape = Qt::ArrowCursor;
    return nativeCursorShape(img, shape) && shape == Qt::IBeamCursor;
}

// True when at least one pixel has meaningful alpha; an all-transparent remote
// cursor bitmap must never be installed as a blank cursor (it would make the
// pointer "disappear" on text-selection states).
inline bool hasVisiblePixels(const QImage &img)
{
    if (img.isNull()) return false;
    const int w = img.width(), h = img.height();
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            if (((img.pixel(x, y) >> 24) & 0xff) >= 32) return true;
        }
    }
    return false;
}

// Decode an RDP pointer (XOR color + AND transparency masks) into ARGB32.
// FreeRDP's _update_read_pointer_color() pads both masks to a 2-byte scanline
// boundary; AND bits are MSB-first with 1 = transparent. Both masks are
// BOTTOM-UP (first scanline in the PDU is the bottom row of the cursor).
// MS-RDPBCGR allows lengthAndMask / lengthXorMask to be 0, meaning an implicit
// all-zero plane: Windows commonly sends monochrome I-beam and resize pointers
// with xorBpp=1, lengthXorMask=0 and xorMaskData=NULL (black XOR plane; the AND
// mask defines the silhouette). Unpadded compact scanlines are also accepted.
inline QImage rdpPointerToImage(uint32_t width, uint32_t height, uint32_t xorBpp,
                                const uint8_t *xorData, uint32_t xorLen,
                                const uint8_t *andData, uint32_t andLen)
{
    if (width == 0 || height == 0 || width > 96 || height > 96) return QImage();
    const int w = (int)width, h = (int)height;
    const int andBits = (7 + w) / 8;
    const int andStride = ((1 + andBits) / 2) * 2;
    const int bpp = (int)xorBpp;
    if (bpp != 32 && bpp != 24 && bpp != 16 && bpp != 8 && bpp != 1)
        return QImage();
    const int xorBits = (7 + bpp * w) / 8;
    const int xorStride = ((1 + xorBits) / 2) * 2;

    static const uint8_t zeroPlane[512] = {0}; // >= 96 * 32 / 8 = 384
    const bool hasAnd = (andData != nullptr && andLen > 0);
    const bool hasXor = (xorData != nullptr && xorLen > 0);
    int andRowStride = 0, xorRowStride = 0;
    if (hasAnd) {
        if ((uint32_t)andStride * h <= andLen) andRowStride = andStride;
        else if ((uint32_t)andBits * h <= andLen) andRowStride = andBits;
        else return QImage();
    }
    if (hasXor) {
        if ((uint32_t)xorStride * h <= xorLen) xorRowStride = xorStride;
        else if ((uint32_t)xorBits * h <= xorLen) xorRowStride = xorBits;
        else return QImage();
    }

    // Windows RDP sends the text I-beam with an ALL-ONE AND mask (every pixel
    // "transparent" per MS-RDPBCGR) and a white I-beam drawn in the XOR plane:
    //   AND ones=1024/1024, XOR = 32x32 24bpp with a 1px vertical stem + serifs.
    // A strict AND-first decode then yields an all-transparent image, which
    // makes setRemoteCursor() keep the previous cursor (e.g. SizeWE). When AND
    // marks everything transparent but XOR has visible (non-black) pixels,
    // reconstruct the cursor from XOR alone.
    bool xorOnly = false;
    if (hasAnd && hasXor) {
        int andOpaque = 0;
        for (int y = 0; y < h; ++y) {
            const uint8_t *aRow = andData + y * andRowStride;
            for (int x = 0; x < w; ++x)
                if (!((aRow[x >> 3] >> (7 - (x & 7))) & 1)) ++andOpaque;
        }
        if (andOpaque == 0) {
            for (uint32_t i = 0; i < xorLen; ++i) {
                if (xorData[i] != 0) { xorOnly = true; break; }
            }
        }
    }

    QImage img(w, h, QImage::Format_ARGB32);
    img.fill(Qt::transparent);
    int monoOpaque = 0, monoWhite = 0;
    for (int y = 0; y < h; ++y) {
        const int srcY = h - 1 - y;
        const uint8_t *aRow = hasAnd ? (andData + srcY * andRowStride) : zeroPlane;
        const uint8_t *xRow = hasXor ? (xorData + srcY * xorRowStride) : zeroPlane;
        QRgb *dst = reinterpret_cast<QRgb *>(img.scanLine(y));
        for (int x = 0; x < w; ++x) {
            const bool andTransparent = (aRow[x >> 3] >> (7 - (x & 7))) & 1;
            if (andTransparent && !xorOnly) { dst[x] = 0; continue; }
            int r = 0, g = 0, b = 0, a = 255;
            if (bpp == 32) {
                b = xRow[x * 4]; g = xRow[x * 4 + 1]; r = xRow[x * 4 + 2];
                int xa = xRow[x * 4 + 3];
                if (xa > 0) a = xa;
            } else if (bpp == 24) {
                b = xRow[x * 3]; g = xRow[x * 3 + 1]; r = xRow[x * 3 + 2];
            } else if (bpp == 16) {
                uint16_t v = (uint16_t)(xRow[x * 2] | (xRow[x * 2 + 1] << 8));
                r = ((v >> 10) & 31) * 255 / 31;
                g = ((v >> 5) & 31) * 255 / 31;
                b = (v & 31) * 255 / 31;
            } else if (bpp == 1) {
                // MS-RDPBCGR 1-bpp XOR plane: 1 = white, 0 = black.
                int bit = (xRow[x >> 3] >> (7 - (x & 7))) & 1;
                r = g = b = bit ? 255 : 0;
                ++monoOpaque;
                if (bit) ++monoWhite;
            } else {
                b = g = r = xRow[x];
            }
            if (xorOnly && r == 0 && g == 0 && b == 0) { dst[x] = 0; continue; }
            dst[x] = qRgba(r, g, b, a);
        }
    }
    // Normalise an all-black 1-bpp pointer to white: Windows sends some
    // monochrome cursors (incl. empty-XOR I-beams) with a zero XOR plane while
    // 32-bpp cursors carry white fill, which made resize colours inconsistent.
    if (bpp == 1 && monoOpaque > 0 && monoWhite * 50 < monoOpaque) {
        for (int y = 0; y < h; ++y) {
            QRgb *dst = reinterpret_cast<QRgb *>(img.scanLine(y));
            for (int x = 0; x < w; ++x) {
                if (qAlpha(dst[x]) > 0) dst[x] = qRgba(255, 255, 255, 255);
            }
        }
    }
    return img;
}

#endif // CURSORUTIL_H
