#include "vncwidget.h"
#include "sshtunnel.h"
#include "cursorutil.h"

#include <rfb/rfbclient.h>
#include <rfb/keysym.h>

#include <QApplication>
#include <QGuiApplication>
#include <QScreen>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QPainter>
#include <QPixmap>
#include <QMouseEvent>
#include <QKeyEvent>
#include <QShowEvent>
#include <QResizeEvent>
#include <QFrame>
#include <QStyle>
#include <QCursor>
#include <QDebug>
#include <QMessageBox>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cerrno>
#include <QMutex>
#include <unistd.h>
#include <sys/socket.h>

// Per-client callback binding: never use process-global worker/password state,
// otherwise multiple VNC tabs (or a stale worker) corrupt each other's client.
static char g_vncWorkerTag = 0;

static VncWorker *workerForClient(rfbClient *cl)
{
    return cl ? static_cast<VncWorker *>(rfbClientGetClientData(cl, &g_vncWorkerTag)) : nullptr;
}

// libvncclient 0.9.11 invokes GotFrameBufferUpdate once per decoded rectangle
// WITHOUT a null check. Doing a full-frame QImage copy + repaint there causes
// severe lag when the server sends many rectangles. Keep it as a no-op and do
// one capture per FramebufferUpdate message via FinishedFrameBufferUpdate.
static void gotFrameBuffer(rfbClient *cl, int x, int y, int w, int h)
{
    Q_UNUSED(cl); Q_UNUSED(x); Q_UNUSED(y); Q_UNUSED(w); Q_UNUSED(h);
}

static void finishedFrameBuffer(rfbClient *cl)
{
    if (VncWorker *w = workerForClient(cl)) w->captureClientFrame(cl);
}

// libvncclient 0.9.11's HandleCursorShape() decodes XCursor/RichCursor into
// client->rcSource (width*height*bytesPerPixel, encoded per client->format) and
// expands the RFB bitmask into client->rcMask (width*height bytes, 0/1 where
// 1 = valid/opaque pixel). Forward it to the canvas so the remote cursor shape
// (resize arrows on window borders, text I-beam, etc.) shows locally.
static void gotCursorShape(rfbClient *cl, int xhot, int yhot,
                           int width, int height, int bytesPerPixel)
{
    VncWorker *w = workerForClient(cl);
    if (!w || !cl || !cl->rcSource || !cl->rcMask) return;
    if (width <= 0 || height <= 0 || width > 256 || height > 256) return;
    if (bytesPerPixel < 1 || bytesPerPixel > 4) return;

    const rfbPixelFormat &fmt = cl->format;
    const int srcStride = width * bytesPerPixel;
    QImage img(width, height, QImage::Format_ARGB32);
    img.fill(Qt::transparent);
    auto channel = [](quint32 px, int shift, int max) -> int {
        if (max <= 0) return 0;
        return (int)(((px >> shift) & (quint32)max) * 255 / max);
    };
    for (int y = 0; y < height; ++y) {
        const uint8_t *sRow = cl->rcSource + y * srcStride;
        const uint8_t *mRow = cl->rcMask + y * width;
        QRgb *dst = reinterpret_cast<QRgb *>(img.scanLine(y));
        for (int x = 0; x < width; ++x) {
            if (!mRow[x]) { dst[x] = 0; continue; }
            quint32 px = 0;
            const uint8_t *p = sRow + x * bytesPerPixel;
            if (fmt.bigEndian) {
                for (int i = 0; i < bytesPerPixel; ++i) px = (px << 8) | p[i];
            } else {
                for (int i = bytesPerPixel - 1; i >= 0; --i) px = (px << 8) | p[i];
            }
            int r = fmt.trueColour ? channel(px, fmt.redShift, fmt.redMax) : 0;
            int g = fmt.trueColour ? channel(px, fmt.greenShift, fmt.greenMax) : 0;
            int b = fmt.trueColour ? channel(px, fmt.blueShift, fmt.blueMax) : 0;
            dst[x] = qRgb(r, g, b);
        }
    }
    emit w->cursorShape(img, xhot, yhot);
}

static char *getVncPassword(rfbClient *cl)
{
    VncWorker *w = workerForClient(cl);
    QString pw = w ? w->vncPassword() : QString();
    return strdup(pw.toUtf8().constData());
}

// Encodings priority strings (space separated as parsed by SetFormatAndEncodings).
// libvncclient 0.9.11/0.9.12's default list includes "ultra", whose Ultra
// decoder has known failures ("ultra error: rectangle has 0 uncompressed bytes",
// "Ultra decompressed unexpected amount of data") that make
// HandleRFBServerMessage() return FALSE and drop the session.
// Also exclude "zywrle": its decoder mutates client->appData.qualityLevel and
// has fragile boundary handling on small rectangles; combined with Tight+JPEG
// (enableJPEG=TRUE) this is a frequent cause of "消息处理失败" during dense
// text-selection updates on x11vnc. Stick to lossless Tight/ZRLE/Zlib/Hextile.
static const char *vncEncodingsString(int enc)
{
    switch (enc) {
    case 1: return "tight zrle zlibhex zlib hextile copyrect raw";
    case 2: return "zrle tight zlibhex zlib hextile copyrect raw";
    case 3: return "tight zrle zlib hextile copyrect raw";
    case 4: return "zlib zlibhex tight zrle hextile copyrect raw";
    case 5: return "hextile copyrect raw";
    case 6: return "raw";
    default: return "tight zrle hextile zlibhex zlib copyrect raw";
    }
}

// Capture libvncclient's internal error text so a failed message decode can be
// reported with its real cause instead of a generic "消息处理失败".
static QMutex g_vncErrMutex;
static QString g_lastVncErr;
static void vncClientErrHook(const char *format, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, format);
    vsnprintf(buf, sizeof(buf), format, ap);
    va_end(ap);
    QString msg = QString::fromLocal8Bit(buf).trimmed();
    if (msg.isEmpty()) return;
    {
        QMutexLocker lk(&g_vncErrMutex);
        g_lastVncErr = msg;
    }
    fprintf(stderr, "[libvncclient] %s\n", msg.toLocal8Bit().constData());
}
static QString lastVncClientErr()
{
    QMutexLocker lk(&g_vncErrMutex);
    return g_lastVncErr;
}

// ---------------- VncWorker ----------------

VncWorker::VncWorker(const Session &s, QObject *parent)
    : QThread(parent), m_session(s)
{
}

VncWorker::~VncWorker()
{
    stop();
}

void VncWorker::stop()
{
    m_running = false;
    // Wake the blocking WaitForMessage() via shutdown() instead of close():
    // close() from another thread can recycle the fd before the worker leaves
    // WaitForMessage(), making libvncclient parse unrelated data and corrupting
    // the rfbClient struct (observed SIGSEGV inside rfbClientCleanup).
    QMutexLocker lk(&m_clientMutex);
    if (m_client && m_client->sock >= 0)
        shutdown(m_client->sock, SHUT_RDWR);
}

void VncWorker::sendPointer(int x, int y, int buttonMask)
{
    QMutexLocker lk(&m_inputMutex);
    m_inputQueue.append({1, x, y, buttonMask, 0, false});
}

void VncWorker::sendKey(unsigned int keysym, bool down)
{
    QMutexLocker lk(&m_inputMutex);
    m_inputQueue.append({2, 0, 0, 0, keysym, down});
}

QImage VncWorker::grabFrame()
{
    QMutexLocker lk(&m_frameMutex);
    return m_frame;
}

void VncWorker::captureClientFrame(rfbClient *cl)
{
    if (!cl || !cl->frameBuffer || cl->width <= 0 || cl->height <= 0) return;
    const rfbPixelFormat &fmt = cl->format;
    const int bpp = fmt.bitsPerPixel / 8;
    const int w = cl->width, h = cl->height;
    if (bpp < 1 || bpp > 4) return;

    // IMPORTANT: libvncclient's rfbGetClient(8,3,4) requests little-endian
    // 32bpp RGBX (redShift=0, greenShift=8, blueShift=16), so framebuffer bytes
    // are R,G,B,X. QImage::Format_RGB32 on little-endian expects B,G,R,X --
    // treating the buffer as Format_RGB32 swaps red and blue (blue UI turns red).
    // Always decode according to cl->format instead of assuming a byte layout.
    QImage img(w, h, QImage::Format_ARGB32);
    const int srcStride = w * bpp;
    auto channel = [](quint32 px, int shift, int max) -> int {
        return (max > 0) ? (int)(((px >> shift) & (quint32)max) * 255 / max) : 0;
    };
    const bool fastRgbx = fmt.trueColour && !fmt.bigEndian && bpp == 4 &&
                          fmt.redMax == 255 && fmt.greenMax == 255 && fmt.blueMax == 255 &&
                          fmt.redShift == 0 && fmt.greenShift == 8 && fmt.blueShift == 16;
    for (int y = 0; y < h; ++y) {
        const uint8_t *sRow = (const uint8_t *)cl->frameBuffer + (size_t)y * srcStride;
        QRgb *dst = reinterpret_cast<QRgb *>(img.scanLine(y));
        if (fastRgbx) {
            for (int x = 0; x < w; ++x) {
                const uint8_t *p = sRow + x * 4;
                dst[x] = qRgb(p[0], p[1], p[2]);
            }
        } else {
            for (int x = 0; x < w; ++x) {
                const uint8_t *p = sRow + x * bpp;
                quint32 px = 0;
                if (fmt.bigEndian) {
                    for (int i = 0; i < bpp; ++i) px = (px << 8) | p[i];
                } else {
                    for (int i = bpp - 1; i >= 0; --i) px = (px << 8) | p[i];
                }
                int r = fmt.trueColour ? channel(px, fmt.redShift, fmt.redMax) : 0;
                int g = fmt.trueColour ? channel(px, fmt.greenShift, fmt.greenMax) : 0;
                int b = fmt.trueColour ? channel(px, fmt.blueShift, fmt.blueMax) : 0;
                dst[x] = qRgb(r, g, b);
            }
        }
    }
    {
        QMutexLocker lk(&m_frameMutex);
        m_frame = img;
    }
    emit frameUpdated(0, 0, w, h);
}

void VncWorker::run()
{
    m_running = true;
    QString vncHost = m_session.host;
    int vncPort = m_session.port;
    m_vncPassword = m_session.password;

    // Optional SSH tunnel: forward a local loopback port over SSH to the remote
    // machine's own 127.0.0.1:<port>, then let libvncclient connect locally.
    SshTunnel tunnel(m_session);
    if (m_session.sshTunnel) {
        QString tunnelErr;
        int localPort = tunnel.start(&tunnelErr);
        if (localPort < 0) {
            emit error(tunnelErr.isEmpty() ? "SSH 隧道建立失败" : tunnelErr);
            emit finishedSession();
            return;
        }
        vncHost = "127.0.0.1";
        vncPort = localPort;
        if (!m_session.vncPassword.isEmpty()) m_vncPassword = m_session.vncPassword;
        emit tunnelEstablished(localPort);
    }

    // On a dropped peer we stop the worker and let VncWidget show a
    // "重连 / 关闭" prompt; reconnecting is an explicit user action now.
    while (m_running) {
    {
        QMutexLocker lk(&g_vncErrMutex);
        g_lastVncErr.clear();
    }
    rfbClientErr = vncClientErrHook;
    rfbClient *cl = rfbGetClient(8, 3, 4);
    if (!cl) { emit error("无法创建 VNC 客户端"); break; }
    cl->serverHost = strdup(vncHost.toUtf8().constData());
    cl->serverPort = vncPort;
    cl->GotFrameBufferUpdate = gotFrameBuffer;
    cl->FinishedFrameBufferUpdate = finishedFrameBuffer;
    cl->GotCursorShape = gotCursorShape;
    cl->GetPassword = getVncPassword;
    // Cursor display is user-selectable (vncCursorMode):
    //   0 = server cursor: do NOT advertise cursor pseudo-encodings so x11vnc
    //       composites the real X11 cursor into the framebuffer, and hide the
    //       local Qt cursor -> only one (exact, native) cursor is visible.
    //   1 = local cursor: advertise XCursor/RichCursor so the server does not
    //       paint into the framebuffer, and drive the local Qt cursor from
    //       GotCursorShape -> only the local cursor is visible.
    //   2 = both: server paints into the framebuffer and the local default
    //       arrow is also shown (legacy behaviour).
    cl->appData.useRemoteCursor = (m_session.vncCursorMode == 1) ? TRUE : FALSE;
    cl->appData.encodingsString = vncEncodingsString(m_session.vncEncoding);
    cl->appData.compressLevel = m_session.vncCompressLevel;
    cl->appData.qualityLevel = m_session.vncQualityLevel;
    // Tight+JPEG produces decoding failures in libvncclient 0.9.11/0.9.12 on
    // small text-selection rectangles (and blurs text). Use lossless zlib only.
    cl->appData.enableJPEG = FALSE;
    rfbClientSetClientData(cl, &g_vncWorkerTag, this);
    {
        QMutexLocker lk(&m_clientMutex);
        m_client = cl;
    }

    int argc = 0;
    char **argv = nullptr;
    if (!rfbInitClient(cl, &argc, argv)) {
        // libvncclient 0.9.11's rfbInitClient() already calls rfbClientCleanup()
        // on failure (which frees `cl` itself). Calling it again here is a
        // double-free / use-after-free and crashes the whole app on bad password
        // or unreachable server.
        {
            QMutexLocker lk(&m_clientMutex);
            m_client = nullptr;
        }
        emit error(QString("VNC 连接失败: %1:%2（请检查地址与密码）")
                       .arg(vncHost).arg(vncPort));
        break;
    }
    emit connected(cl->width, cl->height);
    // Discard input queued while disconnected, and release any button that was
    // held down when the peer vanished so the fresh session cannot stick-drag.
    {
        QMutexLocker lk(&m_inputMutex);
        m_inputQueue.clear();
    }
    SendPointerEvent(cl, 0, 0, 0);
    SendFramebufferUpdateRequest(cl, 0, 0, cl->width, cl->height, FALSE);

    int consecutiveDecodeErrors = 0;
    QString dropDetail;
    bool peerDropped = false;
    while (m_running) {
        int n = WaitForMessage(cl, 20000);
        if (n < 0) {
            if (!m_running) break;
            peerDropped = true;
            dropDetail = "VNC 连接中断";
            break;
        }
        if (n > 0) {
            // Clear stale libvncclient log text so the error shown below always
            // belongs to this message, not to an earlier handshake / log line.
            {
                QMutexLocker lk(&g_vncErrMutex);
                g_lastVncErr.clear();
            }
            if (!HandleRFBServerMessage(cl)) {
                if (!m_running) break;
                // Distinguish a transient decode/read error from a closed peer:
                // MSG_PEEK detects EOF/reset without consuming any bytes.
                bool socketAlive = true;
                if (cl->sock >= 0) {
                    char probe;
                    const ssize_t r = recv(cl->sock, &probe, 1, MSG_PEEK | MSG_DONTWAIT);
                    if (r == 0) socketAlive = false;
                    else if (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK &&
                             errno != EINTR) socketAlive = false;
                }
                QString detail = lastVncClientErr();
                if (detail.size() > 120) detail = detail.left(120);
                detail.replace('\n', ' ');
                if (socketAlive && ++consecutiveDecodeErrors <= 3) {
                    // Stream desync / temporary read failure while the TCP
                    // connection is still up: request a full non-incremental
                    // frame to resynchronise instead of dropping the session.
                    qWarning() << "[VNC] recoverable message error (errno="
                               << errno << "):" << detail << "- resyncing";
                    SendFramebufferUpdateRequest(cl, 0, 0, cl->width, cl->height, FALSE);
                    continue;
                }
                qWarning() << "[VNC] HandleRFBServerMessage failed (errno="
                           << errno << " socketAlive=" << socketAlive << "):" << detail;
                peerDropped = true;
                if (!detail.isEmpty())
                    dropDetail = QString("VNC 消息处理失败（%1）").arg(detail);
                else if (errno && socketAlive)
                    dropDetail = QString("VNC 消息处理失败（%1）").arg(strerror(errno));
                else
                    dropDetail = QString("VNC 消息处理失败");
                break;
            }
            consecutiveDecodeErrors = 0;
        }
        QList<InputEvt> evts;
        {
            QMutexLocker lk(&m_inputMutex);
            evts = m_inputQueue; m_inputQueue.clear();
        }
        for (const InputEvt &e : evts) {
            if (e.type == 1) SendPointerEvent(cl, e.x, e.y, e.mask);
            else if (e.type == 2) SendKeyEvent(cl, e.keysym, e.down ? TRUE : FALSE);
        }
        // HandleRFBServerMessage() already sends the incremental update request
        // before FinishedFrameBufferUpdate; do not send a second one here.
    }
    {
        QMutexLocker lk(&m_clientMutex);
        m_client = nullptr;
    }
    rfbClientCleanup(cl);

    if (peerDropped && m_running) emit connectionDropped(dropDetail);
    break;
    }
    emit finishedSession();
}

// ---------------- VncCanvas ----------------

VncCanvas::VncCanvas(VncWorker *worker, QWidget *parent)
    : QWidget(parent), m_worker(worker)
{
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setAttribute(Qt::WA_OpaquePaintEvent);
    setAttribute(Qt::WA_InputMethodEnabled, false);
}

void VncCanvas::setFrame(const QImage &img)
{
    QSize oldSize;
    {
        QMutexLocker lk(&m_imageMutex);
        oldSize = m_image.size();
        m_image = img;
    }
    if (oldSize != img.size()) {
        resize(sizeHint());
        updateGeometry();
    }
    update();
}

void VncCanvas::setViewMode(VncViewMode mode)
{
    if (m_mode == mode) return;
    m_mode = mode;
    resize(sizeHint());
    updateGeometry();
    update();
}

void VncCanvas::setViewportSize(const QSize &viewport)
{
    if (m_viewport == viewport) return;
    m_viewport = viewport;
    resize(sizeHint());
    updateGeometry();
    update();
}

void VncCanvas::setCursorHidden()
{
    m_lastCursorImg = QImage();
    m_lastCursorHotX = m_lastCursorHotY = -1;
    setCursor(Qt::BlankCursor);
}

void VncCanvas::setCursorDefault()
{
    m_lastCursorImg = QImage();
    m_lastCursorHotX = m_lastCursorHotY = -1;
    unsetCursor();
}

void VncCanvas::resetButtons()
{
    m_buttonMask = 0;
}

void VncCanvas::setRemoteCursor(const QImage &img, int hotX, int hotY)
{
    if (img.isNull()) {
        m_lastCursorImg = QImage();
        m_lastCursorHotX = m_lastCursorHotY = -1;
        unsetCursor();
        return;
    }
    // Ignore all-transparent pointer bitmaps; installing them would blank out
    // the pointer instead of keeping the last visible shape.
    if (!hasVisiblePixels(img)) return;
    // Thin-skeleton pointers (I-beam, vertical/horizontal resize arrows,
    // crosshair) render unreliably from tiny custom pixmaps on X11 (blank /
    // unchanged arrow). Map them to Qt's native shapes so every state is crisp.
    Qt::CursorShape nativeShape = Qt::ArrowCursor;
    if (nativeCursorShape(img, nativeShape)) {
        m_lastCursorImg = QImage();
        m_lastCursorHotX = m_lastCursorHotY = -1;
        setCursor(nativeShape);
        return;
    }
    hotX = qBound(0, hotX, img.width() - 1);
    hotY = qBound(0, hotY, img.height() - 1);
    if (hotX == m_lastCursorHotX && hotY == m_lastCursorHotY
        && img.width() == m_lastCursorImg.width()
        && img.height() == m_lastCursorImg.height()
        && img.constBits() && m_lastCursorImg.constBits()
        && memcmp(img.constBits(), m_lastCursorImg.constBits(),
                  (size_t)img.byteCount()) == 0)
        return;
    m_lastCursorImg = img.copy();
    m_lastCursorHotX = hotX;
    m_lastCursorHotY = hotY;
    setCursor(QCursor(QPixmap::fromImage(img), hotX, hotY));
}

QSize VncCanvas::sizeHint() const
{
    QMutexLocker lk(&m_imageMutex);
    if (m_image.isNull()) return QSize(800, 600);
    const qreal dpr = devicePixelRatioF();
    const QSize logical(std::ceil(m_image.width() / dpr), std::ceil(m_image.height() / dpr));
    if (m_mode == VncViewMode::FitWindow)
        return m_viewport.isValid() ? m_viewport : QSize(800, 600);
    // Exact1To1: expand to the full viewport when the frame fits so QScrollArea
    // never shows spurious scrollbars from 1px rounding; otherwise keep the
    // exact logical size so the user can scroll to every physical pixel.
    if (m_viewport.isValid() && logical.width() <= m_viewport.width() + 4
        && logical.height() <= m_viewport.height() + 4)
        return m_viewport;
    return logical;
}

QRectF VncCanvas::imageRect() const
{
    if (m_image.isNull()) return QRectF();
    const qreal dpr = devicePixelRatioF();
    const QSizeF logicalImg(m_image.width() / dpr, m_image.height() / dpr);
    const QSizeF canvas(size());
    if (m_mode == VncViewMode::Exact1To1) {
        const qreal x = (canvas.width() - logicalImg.width()) / 2.0;
        const qreal y = (canvas.height() - logicalImg.height()) / 2.0;
        return QRectF(qMax(0.0, x), qMax(0.0, y), logicalImg.width(), logicalImg.height());
    }
    QSizeF scaled = logicalImg.scaled(canvas, Qt::KeepAspectRatio);
    return QRectF((canvas.width() - scaled.width()) / 2.0,
                  (canvas.height() - scaled.height()) / 2.0,
                  scaled.width(), scaled.height());
}

void VncCanvas::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    QMutexLocker lk(&m_imageMutex);
    if (m_image.isNull()) {
        p.fillRect(rect(), QColor(0x16, 0x1a, 0x22));
        p.setPen(QColor(0x9a, 0xa4, 0xb4));
        p.drawText(rect(), Qt::AlignCenter, "等待画面更新...");
        return;
    }
    p.fillRect(rect(), QColor(0x0b, 0x0d, 0x12));
    QRectF target = imageRect();
    p.setRenderHint(QPainter::SmoothPixmapTransform, m_mode == VncViewMode::FitWindow);
    p.drawImage(target, m_image);
}

QPointF VncCanvas::toRemote(const QPoint &pos) const
{
    if (m_image.isNull()) return QPointF(0, 0);
    QRectF r = imageRect();
    if (r.width() <= 0 || r.height() <= 0) return QPointF(0, 0);
    double sx = double(m_image.width()) / r.width();
    double sy = double(m_image.height()) / r.height();
    return QPointF((pos.x() - r.x()) * sx, (pos.y() - r.y()) * sy);
}

void VncCanvas::sendAt(const QPoint &pos, int buttonMask)
{
    if (!m_worker) return;
    int rx, ry;
    {
        QMutexLocker lk(&m_imageMutex);
        QPointF r = toRemote(pos);
        rx = qBound(0, (int)std::round(r.x()), qMax(0, m_image.width() - 1));
        ry = qBound(0, (int)std::round(r.y()), qMax(0, m_image.height() - 1));
    }
    m_worker->sendPointer(rx, ry, buttonMask);
}

void VncCanvas::mousePressEvent(QMouseEvent *e)
{
    setFocus();
    m_buttonMask = 0;
    if (e->button() & Qt::LeftButton) m_buttonMask |= 1;
    if (e->button() & Qt::MiddleButton) m_buttonMask |= 2;
    if (e->button() & Qt::RightButton) m_buttonMask |= 4;
    sendAt(e->pos(), m_buttonMask);
    e->accept();
}

void VncCanvas::mouseReleaseEvent(QMouseEvent *e)
{
    m_buttonMask = 0;
    sendAt(e->pos(), 0);
    e->accept();
}

void VncCanvas::mouseMoveEvent(QMouseEvent *e)
{
    sendAt(e->pos(), m_buttonMask);
    e->accept();
}

unsigned int VncCanvas::qtKeyToKeysym(int key, const QString &text,
                                      Qt::KeyboardModifiers mods)
{
    // Special/navigation keys MUST be resolved before inspecting text():
    // Qt supplies text() for Backspace ("\b", U+0008), Delete ("\x7f", U+007F),
    // Tab ("\t"), Return ("\r"), Escape ("\x1b"), etc. Passing those through
    // the text branch yields bogus keysyms (0x01000008 / 0x0100007f or ASCII
    // control codes) that X11/RFB servers cannot map to a keycode, so the
    // keystroke silently disappears.
    if (mods & Qt::KeypadModifier) {
        static const QHash<int, unsigned int> kpMap = {
            {Qt::Key_0, XK_KP_0}, {Qt::Key_1, XK_KP_1}, {Qt::Key_2, XK_KP_2},
            {Qt::Key_3, XK_KP_3}, {Qt::Key_4, XK_KP_4}, {Qt::Key_5, XK_KP_5},
            {Qt::Key_6, XK_KP_6}, {Qt::Key_7, XK_KP_7}, {Qt::Key_8, XK_KP_8},
            {Qt::Key_9, XK_KP_9}, {Qt::Key_Delete, XK_KP_Decimal},
            {Qt::Key_Comma, XK_KP_Decimal}, {Qt::Key_Period, XK_KP_Decimal},
            {Qt::Key_Enter, XK_KP_Enter}, {Qt::Key_Return, XK_KP_Enter},
            {Qt::Key_Plus, XK_KP_Add}, {Qt::Key_Minus, XK_KP_Subtract},
            {Qt::Key_Asterisk, XK_KP_Multiply}, {Qt::Key_Slash, XK_KP_Divide},
            {Qt::Key_Equal, XK_KP_Equal}, {Qt::Key_Space, XK_KP_Space},
            {Qt::Key_Tab, XK_KP_Tab}
        };
        auto kit = kpMap.constFind(key);
        if (kit != kpMap.constEnd()) return kit.value();
    }
    static const QHash<int, unsigned int> map = {
        {Qt::Key_Return, XK_Return}, {Qt::Key_Enter, XK_KP_Enter},
        {Qt::Key_Backspace, XK_BackSpace}, {Qt::Key_Backtab, XK_ISO_Left_Tab},
        {Qt::Key_Tab, XK_Tab},
        {Qt::Key_Escape, XK_Escape}, {Qt::Key_Delete, XK_Delete},
        {Qt::Key_Insert, XK_Insert}, {Qt::Key_Home, XK_Home},
        {Qt::Key_End, XK_End}, {Qt::Key_PageUp, XK_Prior},
        {Qt::Key_PageDown, XK_Next}, {Qt::Key_Up, XK_Up},
        {Qt::Key_Down, XK_Down}, {Qt::Key_Left, XK_Left},
        {Qt::Key_Right, XK_Right}, {Qt::Key_Shift, XK_Shift_L},
        {Qt::Key_Control, XK_Control_L}, {Qt::Key_Alt, XK_Alt_L},
        {Qt::Key_AltGr, XK_ISO_Level3_Shift}, {Qt::Key_Meta, XK_Meta_L},
        {Qt::Key_Super_L, XK_Super_L}, {Qt::Key_Super_R, XK_Super_R},
        {Qt::Key_Menu, XK_Menu}, {Qt::Key_Multi_key, XK_Multi_key},
        {Qt::Key_CapsLock, XK_Caps_Lock}, {Qt::Key_NumLock, XK_Num_Lock},
        {Qt::Key_ScrollLock, XK_Scroll_Lock},
        {Qt::Key_Pause, XK_Pause}, {Qt::Key_Print, XK_Print},
        {Qt::Key_SysReq, XK_Sys_Req},
        {Qt::Key_Space, XK_space}, {Qt::Key_F1, XK_F1}, {Qt::Key_F2, XK_F2},
        {Qt::Key_F3, XK_F3}, {Qt::Key_F4, XK_F4}, {Qt::Key_F5, XK_F5},
        {Qt::Key_F6, XK_F6}, {Qt::Key_F7, XK_F7}, {Qt::Key_F8, XK_F8},
        {Qt::Key_F9, XK_F9}, {Qt::Key_F10, XK_F10}, {Qt::Key_F11, XK_F11},
        {Qt::Key_F12, XK_F12}
    };
    auto it = map.constFind(key);
    if (it != map.constEnd()) return it.value();

    if (key >= Qt::Key_A && key <= Qt::Key_Z) return key;
    if (key >= Qt::Key_0 && key <= Qt::Key_9) return key;
    if (!text.isEmpty()) {
        ushort ch = text.at(0).unicode();
        if (ch >= 32 && ch < 127) return ch;
        // Only map printable Unicode (>= U+00A0) into the X11 Unicode keysym
        // block; control characters (e.g. DEL 0x7f) have no valid keysym.
        if (ch >= 0xa0) return 0x01000000 | ch;
    }
    return 0;
}

void VncCanvas::keyPressEvent(QKeyEvent *e)
{
    if (e->key() == Qt::Key_Escape && window() && window()->isFullScreen()) {
        // Let MainWindow handle Esc to leave true fullscreen
        QWidget::keyPressEvent(e);
        return;
    }
    unsigned int ks = qtKeyToKeysym(e->key(), e->text(), e->modifiers());
    if (ks && m_worker) m_worker->sendKey(ks, true);
    e->accept();
}

void VncCanvas::keyReleaseEvent(QKeyEvent *e)
{
    if (e->key() == Qt::Key_Escape && window() && window()->isFullScreen()) {
        QWidget::keyReleaseEvent(e);
        return;
    }
    unsigned int ks = qtKeyToKeysym(e->key(), e->text(), e->modifiers());
    if (ks && m_worker) m_worker->sendKey(ks, false);
    e->accept();
}

// ---------------- VncWidget ----------------

VncWidget::VncWidget(const Session &s, QWidget *parent)
    : QWidget(parent), m_session(s)
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    m_bar = new QWidget(this);
    auto *barLayout = new QHBoxLayout(m_bar);
    barLayout->setContentsMargins(8, 0, 8, 0);
    barLayout->setSpacing(8);
    m_status = new QLabel(QString("连接中 VNC %1:%2 ...").arg(s.host).arg(s.port), m_bar);
    m_status->setObjectName("statusBar");
    m_exactBtn = new QPushButton("1:1 点对点", m_bar);
    m_exactBtn->setObjectName("vncBarBtn");
    m_exactBtn->setFixedHeight(28);
    m_exactBtn->setToolTip("按物理像素 1:1 显示远程桌面（无缩放，超出窗口可滚动）");
    m_fitBtn = new QPushButton("适应窗口", m_bar);
    m_fitBtn->setObjectName("vncBarBtn");
    m_fitBtn->setFixedHeight(28);
    m_fitBtn->setToolTip("等比缩放远程桌面以完整铺满当前窗口");
    m_fsBtn = new QPushButton("全屏", m_bar);
    m_fsBtn->setObjectName("vncBarBtn");
    m_fsBtn->setFixedHeight(28);
    m_fsBtn->setToolTip("进入真全屏，只显示远程桌面；鼠标移到屏幕顶部中间 0.5 秒可唤出模式面板");
    barLayout->addWidget(m_status, 1);
    barLayout->addWidget(m_exactBtn);
    barLayout->addWidget(m_fitBtn);
    barLayout->addWidget(m_fsBtn);
    m_bar->setFixedHeight(36);
    root->addWidget(m_bar);

    m_scroll = new QScrollArea(this);
    m_scroll->setWidgetResizable(false);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setAlignment(Qt::AlignCenter);
    m_scroll->setStyleSheet("background: #0b0d12; border: none; margin: 0px; padding: 0px;");
    root->addWidget(m_scroll, 1);

    buildHud();
    syncCanvasGeometry();
    updateModeButtons();

    connect(m_exactBtn, &QPushButton::clicked, this, [this](){ setMode(VncViewMode::Exact1To1); });
    connect(m_fitBtn, &QPushButton::clicked, this, [this](){ setMode(VncViewMode::FitWindow); });
    connect(m_fsBtn, &QPushButton::clicked, this, [this](){
        if (m_fullScreen) exitTrueFullScreen();
        else enterTrueFullScreen();
    });

    m_hoverTimer = new QTimer(this);
    m_hoverTimer->setInterval(40);
    connect(m_hoverTimer, &QTimer::timeout, this, &VncWidget::onHoverTick);
    m_dwellTimer = new QTimer(this);
    m_dwellTimer->setSingleShot(true);
    connect(m_dwellTimer, &QTimer::timeout, this, &VncWidget::showHud);
    startConnection();
}

VncWidget::~VncWidget()
{
    if (m_worker) {
        disconnect(m_worker, nullptr, this, nullptr);
        m_worker->stop();
        if (m_worker->wait(5000))
            delete m_worker;
        else
            qWarning() << "VncWorker did not exit within 5s, leaving it alive";
        m_worker = nullptr;
    }
    delete m_hud;
    m_hud = nullptr;
}

void VncWidget::startConnection()
{
    // Bump generation FIRST so any queued signals from the previous worker
    // (error / connectionDropped / finishedSession already posted to the GUI
    // thread before disconnect()) are ignored once this new session starts.
    // disconnect() alone cannot remove already-queued QMetaCallEvents, which
    // otherwise pop up a stale "连接失败" dialog over an already-connected
    // fresh session after the user clicks 重连.
    const quint64 gen = ++m_generation;
    auto alive = [this, gen]() { return gen == m_generation; };

    // Rebuild worker + canvas so "重连" gets a clean RFB session (including a
    // fresh SSH tunnel when configured). Old worker is stopped and waited on
    // before deletion to avoid use-after-free in its thread.
    if (m_worker) {
        disconnect(m_worker, nullptr, this, nullptr);
        m_worker->stop();
        if (m_worker->wait(5000))
            delete m_worker;
        else {
            qWarning() << "VncWorker did not exit within 5s, leaving it alive";
            m_worker->deleteLater();
        }
        m_worker = nullptr;
    }
    if (m_canvas) {
        m_scroll->takeWidget();
        delete m_canvas;
        m_canvas = nullptr;
    }

    m_errorState = false;
    m_disconnectDialogShown = false;
    m_tunnelPort = 0;
    m_frameSize = QSize();
    m_reportedSize = QSize();
    if (m_status) m_status->setText(QString("正在连接 VNC %1:%2 ...")
                                        .arg(m_session.host).arg(m_session.port));

    // No QObject parent for the worker: deleting a QThread while its thread is
    // still running causes use-after-free in run(). We delete it only after wait().
    m_worker = new VncWorker(m_session, nullptr);
    m_canvas = new VncCanvas(m_worker, m_scroll);
    m_canvas->setViewMode(m_mode);
    m_scroll->setWidget(m_canvas);
    syncCanvasGeometry();
    updateModeButtons();

    connect(m_worker, &VncWorker::tunnelEstablished, this, [this, alive](int p) {
        if (alive()) onTunnelEstablished(p);
    });
    connect(m_worker, &VncWorker::connectionDropped, this, [this, alive](const QString &r) {
        if (alive()) onConnectionDropped(r);
    });
    connect(m_worker, &VncWorker::reconnecting, this, [this, alive](int a) {
        if (alive()) onReconnecting(a);
    });
    connect(m_worker, &VncWorker::connected, this, [this, alive](int w, int h) {
        if (alive()) onConnected(w, h);
    });
    connect(m_worker, &VncWorker::frameUpdated, this, [this, alive]() {
        if (alive()) onFrameUpdated();
    });
    connect(m_worker, &VncWorker::cursorShape, this, [this, alive](const QImage &img, int hotX, int hotY) {
        if (!alive()) return;
        // Only drive the local Qt cursor in "local cursor" mode; in server/both
        // modes the server paints its own cursor into the framebuffer and a
        // stray shape PDU must not create a second local pointer.
        if (m_canvas && m_session.vncCursorMode == 1)
            m_canvas->setRemoteCursor(img, hotX, hotY);
    });
    connect(m_worker, &VncWorker::error, this, [this, alive](const QString &m) {
        if (alive()) onError(m);
    });
    connect(m_worker, &VncWorker::finishedSession, this, [this, alive]() {
        if (alive()) onFinished();
    });
    m_worker->start();
}

void VncWidget::buildHud()
{
    // Qt::Popup grabs pointer/keyboard while shown so HUD clicks do not pass
    // through to the fullscreen canvas (DDE / Qt::Tool issue).
    m_hud = new QFrame(nullptr, Qt::Popup | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    m_hud->setObjectName("vncHud");

    auto *hl = new QHBoxLayout(m_hud);
    hl->setContentsMargins(6, 5, 6, 5);
    hl->setSpacing(4);
    auto *title = new QLabel("显示模式", m_hud);
    title->setObjectName("hudTitle");
    m_hudExactBtn = new QPushButton("1:1 点对点", m_hud);
    m_hudFitBtn = new QPushButton("适应窗口", m_hud);
    auto *exitBtn = new QPushButton("退出全屏", m_hud);
    hl->addWidget(title);
    hl->addWidget(m_hudExactBtn);
    hl->addWidget(m_hudFitBtn);
    hl->addSpacing(4);
    hl->addWidget(exitBtn);

    connect(m_hudExactBtn, &QPushButton::clicked, this, [this](){
        setMode(VncViewMode::Exact1To1);
        hideHud();
        m_hudSuppressed = true;
        restoreCanvasFocus();
    });
    connect(m_hudFitBtn, &QPushButton::clicked, this, [this](){
        setMode(VncViewMode::FitWindow);
        hideHud();
        m_hudSuppressed = true;
        restoreCanvasFocus();
    });
    connect(exitBtn, &QPushButton::clicked, this, &VncWidget::exitTrueFullScreen);
}

void VncWidget::showEvent(QShowEvent *e)
{
    QWidget::showEvent(e);
    if (!m_started) {
        m_started = true;
        QWidget *top = window();
        if (top && top != this) top->installEventFilter(this);
    }
}

bool VncWidget::eventFilter(QObject *obj, QEvent *e)
{
    if (obj == window() && e->type() == QEvent::WindowStateChange) {
        bool fs = window()->isFullScreen();
        if (fs != m_fullScreen) {
            applyFullScreenUi(fs);
            emit immersiveChanged(fs);
        }
    }
    return QWidget::eventFilter(obj, e);
}

void VncWidget::resizeEvent(QResizeEvent *e)
{
    QWidget::resizeEvent(e);
    syncCanvasGeometry();
}

void VncWidget::syncCanvasGeometry()
{
    if (!m_scroll || !m_canvas) return;
    const qreal dpr = devicePixelRatioF();
    const QSize vp = m_scroll->maximumViewportSize();
    const QSize realVp = m_scroll->viewport()->size();
    const QSize frameLogical(m_frameSize.isValid()
                             ? std::ceil(m_frameSize.width() / dpr) : 800,
                             m_frameSize.isValid()
                             ? std::ceil(m_frameSize.height() / dpr) : 600);
    const int tol = 4;
    const bool fits = m_mode == VncViewMode::FitWindow
                      || (frameLogical.width() <= vp.width() + tol
                          && frameLogical.height() <= vp.height() + tol);
    m_scroll->setHorizontalScrollBarPolicy(fits ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAsNeeded);
    m_scroll->setVerticalScrollBarPolicy(fits ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAsNeeded);
    m_canvas->setViewportSize(realVp);
}

void VncWidget::onTunnelEstablished(int localPort)
{
    m_tunnelPort = localPort;
    m_status->setText(QString("SSH 隧道已建立  127.0.0.1:%1 → %2:%3 ...")
                          .arg(localPort).arg(m_session.host).arg(m_session.port));
}

void VncWidget::restoreLocalCursor()
{
    // A passive disconnect may leave Qt::BlankCursor (server-cursor mode) or a
    // stale remote cursor shape on the canvas. Restore the local arrow both on
    // the canvas and on surrounding widgets so the pointer stays visible over
    // the desktop, tab bar and info bar until a new connection applies its mode.
    if (m_canvas) m_canvas->setCursorDefault();
    for (QWidget *w : {static_cast<QWidget *>(this),
                       static_cast<QWidget *>(m_bar),
                       static_cast<QWidget *>(m_scroll),
                       window()}) {
        if (w) w->unsetCursor();
    }
    while (QApplication::overrideCursor())
        QApplication::restoreOverrideCursor();
}

void VncWidget::beginClose()
{
    m_closing = true;
    ++m_generation; // invalidate any already-queued worker signals
    if (m_worker) disconnect(m_worker, nullptr, this, nullptr);
}

void VncWidget::showDisconnectDialog(const QString &title, const QString &msg)
{
    restoreLocalCursor();
    if (m_closing || m_disconnectDialogShown) return;
    m_disconnectDialogShown = true;
    QMessageBox mb(this);
    mb.setIcon(QMessageBox::Warning);
    mb.setWindowTitle(title);
    mb.setText(msg);
    QPushButton *bReconnect = mb.addButton("重连(&R)", QMessageBox::AcceptRole);
    QPushButton *bClose = mb.addButton("关闭(&C)", QMessageBox::RejectRole);
    mb.setDefaultButton(bReconnect);
    mb.exec();
    m_disconnectDialogShown = false;
    if (mb.clickedButton() == bReconnect) {
        if (m_status) m_status->setText("正在重新连接 VNC ...");
        emit statusChanged("正在重新连接");
        startConnection();
    } else {
        emit requestClose();
    }
}

void VncWidget::onConnectionDropped(const QString &reason)
{
    m_errorState = true;
    showDisconnectDialog("远程桌面已断开",
        QString("远程桌面连接已中断：%1\n\n请选择「重连」重新连接，或「关闭」关闭此标签。")
            .arg(reason));
}

void VncWidget::onReconnecting(int attempt)
{
    restoreLocalCursor();
    m_errorState = true;
    if (m_status) m_status->setText(QString("连接中断，正在自动重连（%1/6）…").arg(attempt));
    emit statusChanged(QString("正在自动重连（%1/6）").arg(attempt));
}

void VncWidget::onConnected(int w, int h)
{
    m_errorState = false;
    m_reportedSize = QSize(w, h);
    // Apply the user-selected cursor mode:
    //   0 server cursor: hide local pointer, x11vnc paints the real cursor into
    //     the framebuffer -> exactly one, exact native shape, no double cursor.
    //   1 local cursor: show local default arrow until GotCursorShape supplies
    //     the real remote shape -> only the local Qt cursor is visible.
    //   2 both: local default arrow plus the server-painted cursor.
    if (m_canvas) {
        if (m_session.vncCursorMode == 0) m_canvas->setCursorHidden();
        else m_canvas->setCursorDefault();
        m_canvas->resetButtons();
    }
    updateStatus();
    emit statusChanged("已连接");
}

void VncWidget::onFrameUpdated()
{
    QImage f = m_worker->grabFrame();
    if (!f.isNull() && m_canvas) {
        m_canvas->setFrame(f);
        if (f.size() != m_frameSize) {
            m_frameSize = f.size();
            syncCanvasGeometry();
            if (!m_errorState) updateStatus();
        }
    }
}

void VncWidget::onError(const QString &msg)
{
    m_errorState = true;
    m_status->setText("错误: " + msg);
    emit statusChanged(msg);
    showDisconnectDialog("远程桌面连接失败",
        QString("%1\n\n请选择「重连」重试，或「关闭」关闭此标签。").arg(msg));
}

void VncWidget::onFinished()
{
    restoreLocalCursor();
    m_status->setText(m_status->text() + "  [会话已结束]");
    emit statusChanged("已断开");
}

void VncWidget::updateStatus()
{
    QString target = m_tunnelPort > 0
        ? QString("127.0.0.1:%1 [SSH 隧道 → %2:%3]")
            .arg(m_tunnelPort).arg(m_session.host).arg(m_session.port)
        : QString("%1:%2").arg(m_session.host).arg(m_session.port);
    QSize res = m_frameSize.isValid() ? m_frameSize : m_reportedSize;
    QString mode = m_mode == VncViewMode::Exact1To1 ? "1:1 点对点" : "适应窗口";
    m_status->setText(QString("已连接 VNC  %1  (%2x%3)  %4")
                      .arg(target).arg(res.width()).arg(res.height()).arg(mode));
    updateModeButtons();
}

void VncWidget::updateModeButtons()
{
    for (QPushButton *b : {m_exactBtn, m_hudExactBtn, m_fitBtn, m_hudFitBtn}) {
        if (!b) continue;
        bool isExact = (b == m_exactBtn || b == m_hudExactBtn);
        bool active = isExact == (m_mode == VncViewMode::Exact1To1);
        b->setProperty("active", active);
        b->style()->unpolish(b);
        b->style()->polish(b);
    }
}

void VncWidget::setMode(VncViewMode mode)
{
    m_mode = mode;
    if (m_canvas) m_canvas->setViewMode(m_mode);
    syncCanvasGeometry();
    updateStatus();
}

void VncWidget::applyFullScreenUi(bool fs)
{
    m_fullScreen = fs;
    if (m_bar) m_bar->setVisible(!fs);
    m_fsBtn->setText(fs ? "退出全屏" : "全屏");
    m_hoverTimer->stop();
    m_dwellTimer->stop();
    m_hudSuppressed = false;
    if (!fs) hideHud();
    else m_hoverTimer->start();
    syncCanvasGeometry();
    QTimer::singleShot(0, this, &VncWidget::syncCanvasGeometry);
}

void VncWidget::enterTrueFullScreen()
{
    QWidget *top = window();
    if (!top) return;
    emit immersiveChanged(true);
    if (!top->isFullScreen()) top->showFullScreen();
    applyFullScreenUi(true);
}

void VncWidget::exitTrueFullScreen()
{
    QWidget *top = window();
    if (top && top->isFullScreen()) top->showNormal();
    applyFullScreenUi(false);
    emit immersiveChanged(false);
    restoreCanvasFocus();
}

void VncWidget::restoreCanvasFocus()
{
    QWidget *top = window();
    if (top) top->activateWindow();
    if (m_canvas) m_canvas->setFocus();
}

void VncWidget::onHoverTick()
{
    QScreen *scr = QGuiApplication::primaryScreen();
    if (!scr) return;
    QRect g = scr->geometry();
    int zoneH = qMax(24, (int)std::round(g.height() * 0.04));
    int zoneW = (int)std::round(g.width() * 0.30);
    QRect zone(g.left() + (g.width() - zoneW) / 2, g.top(), zoneW, zoneH);

    QPoint p = QCursor::pos();
    bool inside = zone.contains(p)
                  || (m_hud && m_hud->isVisible() && m_hud->geometry().contains(p));
    if (inside) {
        if (!m_hudSuppressed && !m_hud->isVisible() && !m_dwellTimer->isActive())
            m_dwellTimer->start(500);
    } else {
        m_hudSuppressed = false;
        m_dwellTimer->stop();
        if (m_hud->isVisible()) hideHud();
    }
}

void VncWidget::showHud()
{
    if (!m_fullScreen || !m_hud) return;
    QScreen *scr = QGuiApplication::primaryScreen();
    if (!scr) return;
    QRect g = scr->geometry();
    int zoneW = (int)std::round(g.width() * 0.30);
    int zoneX = g.left() + (g.width() - zoneW) / 2;
    m_hud->adjustSize();
    int x = zoneX + (zoneW - m_hud->width()) / 2;
    m_hud->move(x, g.top() + 2);
    m_hud->show();
    m_hud->raise();
}

void VncWidget::hideHud()
{
    if (m_hud) m_hud->hide();
}
