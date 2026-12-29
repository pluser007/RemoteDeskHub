#include "rdpwidget.h"
#include "cursorutil.h"

#include <freerdp/freerdp.h>
#include <freerdp/settings.h>
#include <freerdp/update.h>
#include <freerdp/pointer.h>
#include <freerdp/graphics.h>
#include <freerdp/cache/pointer.h>
#include <freerdp/input.h>
#include <freerdp/gdi/gdi.h>
#include <freerdp/locale/keyboard.h>
#include <freerdp/scancode.h>
#include <winpr/input.h>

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
#include <QTimer>
#include <QCursor>
#include <QStyle>
#include <QFrame>
#include <QDebug>
#include <QFile>
#include <QMessageBox>
#include <cstring>
#include <cmath>
#include <cstring>

// Custom rdpContext carrying a pointer back to the worker
struct RdpClientContext {
    rdpContext _p;
    RdpWorker *worker;
    pEndPaint origEndPaint;
};

static RdpClientContext *rdpCtx(rdpContext *c)
{
    return reinterpret_cast<RdpClientContext *>(c);
}

// Register through FreeRDP's graphics pointer extension point. The core
// pointer cache calls New/Set/SetNull/SetDefault for every PointerNew,
// PointerColor, PointerCached and PointerSystem PDU, including cache hits.
// We only drive the Qt cursor and never composite a cursor into the GDI
// framebuffer (which would show a duplicate cursor).
static BOOL rdpGdiPointerNew(rdpContext *context, rdpPointer *pointer)
{
    Q_UNUSED(context); Q_UNUSED(pointer);
    return TRUE;
}

static void rdpGdiPointerFree(rdpContext *context, rdpPointer *pointer)
{
    Q_UNUSED(context); Q_UNUSED(pointer);
}

static BOOL rdpGdiPointerSet(rdpContext *context, const rdpPointer *pointer)
{
    RdpClientContext *c = rdpCtx(context);
    if (!c->worker || !pointer) return TRUE;
    QImage img = rdpPointerToImage(pointer->width, pointer->height, pointer->xorBpp,
                                   pointer->xorMaskData, pointer->lengthXorMask,
                                   pointer->andMaskData, pointer->lengthAndMask);
    qWarning().noquote() << QString("[RDPPTR] %1x%2 bpp=%3 hot=(%4,%5) andLen=%6 xorLen=%7 decoded=%8")
        .arg(pointer->width).arg(pointer->height).arg(pointer->xorBpp)
        .arg(pointer->xPos).arg(pointer->yPos)
        .arg(pointer->lengthAndMask).arg(pointer->lengthXorMask)
        .arg(img.isNull() ? QString("FAIL") : QString("%1x%2").arg(img.width()).arg(img.height()));
    if (img.isNull()) return TRUE;
    if (qEnvironmentVariableIsSet("RDH_DUMP_CURSORS")) {
        static int dumpSeq = 0;
        const int seq = ++dumpSeq;
        img.save(QString("/tmp/rdh-ptr-%1.png").arg(seq));
        auto dumpRaw = [&](const char *tag, const BYTE *data, UINT32 len) {
            if (!data || !len) return;
            QFile f(QString("/tmp/rdh-%1-%2.bin").arg(tag).arg(seq));
            if (f.open(QIODevice::WriteOnly)) { f.write((const char *)data, len); f.close(); }
        };
        dumpRaw("and", pointer->andMaskData, pointer->lengthAndMask);
        dumpRaw("xor", pointer->xorMaskData, pointer->lengthXorMask);
    }
    emit c->worker->cursorShape(img, (int)pointer->xPos, (int)pointer->yPos);
    return TRUE;
}

static BOOL rdpGdiPointerSetNull(rdpContext *context)
{
    RdpClientContext *c = rdpCtx(context);
    if (c->worker) emit c->worker->cursorHidden();
    return TRUE;
}

static BOOL rdpGdiPointerSetDefault(rdpContext *context)
{
    RdpClientContext *c = rdpCtx(context);
    if (c->worker) emit c->worker->cursorDefault();
    return TRUE;
}

static BOOL rdpGdiPointerSetPosition(rdpContext *context, UINT32 x, UINT32 y)
{
    Q_UNUSED(context); Q_UNUSED(x); Q_UNUSED(y);
    return TRUE;
}

static BOOL rdpContextNew(freerdp *instance, rdpContext *context)
{
    Q_UNUSED(instance);
    RdpClientContext *c = rdpCtx(context);
    c->worker = nullptr;
    c->origEndPaint = nullptr;
    // NOTE: gdi_init must be called AFTER DesktopWidth/Height are configured,
    // otherwise the framebuffer is locked to FreeRDP's 1024x768 default.
    return TRUE;
}

static void rdpContextFree(freerdp *instance, rdpContext *context)
{
    Q_UNUSED(context);
    if (instance && instance->context && instance->context->gdi)
        gdi_free(instance);
}

// FreeRDP's GDI layer records every drawing primitive's dirty rectangle into
// primary->hdc->hwnd (invalid = bounding box, cinvalid[0..ninvalid-1] = rects).
// Read these BEFORE origEndPaint, which may reset the invalid state.
static BOOL rdpEndPaint(rdpContext *context)
{
    RdpClientContext *c = rdpCtx(context);
    rdpGdi *gdi = context->gdi;
    if (c->worker && gdi && gdi->primary && gdi->primary->hdc) {
        HGDI_WND hwnd = gdi->primary->hdc->hwnd;
        if (hwnd && hwnd->invalid && !hwnd->invalid->null
            && hwnd->invalid->w > 0 && hwnd->invalid->h > 0) {
            if (hwnd->ninvalid > 0 && hwnd->cinvalid && hwnd->ninvalid <= 64) {
                for (INT32 i = 0; i < hwnd->ninvalid; ++i) {
                    const GDI_RGN *r = hwnd->cinvalid + i;
                    if (r && !r->null && r->w > 0 && r->h > 0)
                        c->worker->addDirtyRect(r->x, r->y, r->w, r->h);
                }
            } else {
                c->worker->addDirtyRect(hwnd->invalid->x, hwnd->invalid->y,
                                        hwnd->invalid->w, hwnd->invalid->h);
            }
        } else {
            // No dirty-region info available: fall back to a full frame.
            c->worker->markDirtyFull();
        }
    }
    if (c->origEndPaint) c->origEndPaint(context);
    return TRUE;
}

// ---------------- RdpWorker ----------------

RdpWorker::RdpWorker(const Session &s, const QSize &desktopSize, QObject *parent)
    : QThread(parent), m_session(s), m_desktopSize(desktopSize)
{
}

RdpWorker::~RdpWorker()
{
    stop();
}

void RdpWorker::stop()
{
    m_running = false;
    if (m_instance) freerdp_abort_connect(m_instance);
}

void RdpWorker::addDirtyRect(int x, int y, int w, int h)
{
    if (m_dirtyFull || w <= 0 || h <= 0) return;
    if (x < 0 || y < 0 || x + w > 8192 || y + h > 8192) {
        markDirtyFull();
        return;
    }
    m_pendingDirty |= QRegion(x, y, w, h);
    if (m_pendingDirty.rectCount() > 48)
        m_pendingDirty = QRegion(m_pendingDirty.boundingRect());
}

void RdpWorker::markDirtyFull()
{
    m_dirtyFull = true;
    m_pendingDirty = QRegion();
}

// Coalesce all dirty rectangles accumulated since the previous turn into a
// single transfer of only the changed pixels. Avoids copying / repainting the
// entire 1920x1200 (~9 MB) framebuffer for every small RDP update PDU.
void RdpWorker::flushDirty()
{
    if (!m_dirtyFull && m_pendingDirty.isEmpty()) return;
    rdpGdi *gdi = m_instance && m_instance->context ? m_instance->context->gdi : nullptr;
    if (!gdi || !gdi->primary_buffer || gdi->width <= 0 || gdi->height <= 0) return;
    const int w = gdi->width, h = gdi->height;
    const QSize bufSize(w, h);

    if (m_dirtyFull || m_bufferSize != bufSize) {
        m_pendingDirty = QRegion();
        m_dirtyFull = false;
        m_bufferSize = bufSize;
        // PIXEL_FORMAT_BGRX32 -> B,G,R,X on little-endian == QImage::Format_RGB32
        QImage img((const uchar *)gdi->primary_buffer, w, h,
                   gdi->stride, QImage::Format_RGB32);
        emit fullFrame(img.copy());
        return;
    }

    QRegion dirty = m_pendingDirty;
    m_pendingDirty = QRegion();
    QVector<QRect> rects = dirty.rects();
    if (rects.size() > 24) {
        QRect b = dirty.boundingRect();
        if ((qint64)b.width() * b.height() > (qint64)w * h / 2) {
            QImage img((const uchar *)gdi->primary_buffer, w, h,
                       gdi->stride, QImage::Format_RGB32);
            emit fullFrame(img.copy());
            return;
        }
        rects.clear();
        rects.append(b);
    }
    for (const QRect &r : rects) {
        QRect cr = r.intersected(QRect(0, 0, w, h));
        if (cr.isEmpty()) continue;
        QImage patch(cr.width(), cr.height(), QImage::Format_RGB32);
        const int bpl = cr.width() * 4;
        for (int y = 0; y < cr.height(); ++y) {
            const uchar *src = gdi->primary_buffer
                             + (size_t)(cr.y() + y) * gdi->stride
                             + (size_t)cr.x() * 4;
            std::memcpy(patch.scanLine(y), src, (size_t)bpl);
        }
        emit framePatch(patch, cr);
    }
}

void RdpWorker::sendPointer(int x, int y, quint16 flags)
{
    QMutexLocker lk(&m_inputMutex);
    m_inputQueue.append({1, x, y, flags, 0});
}

void RdpWorker::sendKey(quint16 flags, quint16 scancode)
{
    QMutexLocker lk(&m_inputMutex);
    m_inputQueue.append({2, 0, 0, flags, scancode});
}

void RdpWorker::run()
{
    m_running = true;
    freerdp_keyboard_init(0); // X11 keycode -> RDP scancode table

    freerdp *instance = freerdp_new();
    if (!instance) { emit error("无法创建 FreeRDP 实例"); emit finishedSession(); return; }
    instance->ContextSize = sizeof(RdpClientContext);
    instance->ContextNew = rdpContextNew;
    instance->ContextFree = rdpContextFree;
    if (!freerdp_context_new(instance)) {
        emit error("无法初始化 FreeRDP 上下文");
        freerdp_free(instance);
        emit finishedSession(); return;
    }
    m_instance = instance;
    RdpClientContext *c = rdpCtx(instance->context);
    c->worker = this;
    c->origEndPaint = instance->update->EndPaint;
    instance->update->EndPaint = rdpEndPaint;
    // Route pointer PDU updates through the core pointer cache into our
    // graphics pointer callbacks (covers new/color/cached/system pointers).
    if (instance->update) pointer_cache_register_callbacks(instance->update);
    if (instance->context && instance->context->graphics) {
        rdpPointer proto;
        std::memset(&proto, 0, sizeof(proto));
        proto.size = sizeof(proto);
        proto.New = rdpGdiPointerNew;
        proto.Free = rdpGdiPointerFree;
        proto.Set = rdpGdiPointerSet;
        proto.SetNull = rdpGdiPointerSetNull;
        proto.SetDefault = rdpGdiPointerSetDefault;
        proto.SetPosition = rdpGdiPointerSetPosition;
        graphics_register_pointer(instance->context->graphics, &proto);
    }

    rdpSettings *s = instance->settings;
    freerdp_settings_set_string(s, FreeRDP_ServerHostname, m_session.host.toUtf8().constData());
    freerdp_settings_set_uint32(s, FreeRDP_ServerPort, (UINT32)m_session.port);
    freerdp_settings_set_string(s, FreeRDP_Username, m_session.username.toUtf8().constData());
    freerdp_settings_set_string(s, FreeRDP_Password, m_session.password.toUtf8().constData());
    if (!m_session.domain.isEmpty())
        freerdp_settings_set_string(s, FreeRDP_Domain, m_session.domain.toUtf8().constData());
    freerdp_settings_set_uint32(s, FreeRDP_DesktopWidth, (UINT32)m_desktopSize.width());
    freerdp_settings_set_uint32(s, FreeRDP_DesktopHeight, (UINT32)m_desktopSize.height());
    freerdp_settings_set_uint32(s, FreeRDP_ColorDepth, (UINT32)m_session.colorDepth);
    // desktopScaleFactor (MS-RDPBCGR TS_UD_CS_CORE) is the absolute DPI scale
    // the client requests the server session to use: the server follows the
    // client's choice (e.g. 150 -> a 150% remote session). deviceScaleFactor
    // must be one of 100/140/180, otherwise the server silently ignores BOTH
    // fields; 100 keeps the request as a pure absolute desktop scale.
    int scale = qBound(100, m_session.rdpDesktopScale > 0 ? m_session.rdpDesktopScale : 100, 500);
    freerdp_settings_set_uint32(s, FreeRDP_DesktopScaleFactor, (UINT32)scale);
    freerdp_settings_set_uint32(s, FreeRDP_DeviceScaleFactor, 100);
    freerdp_settings_set_bool(s, FreeRDP_IgnoreCertificate, TRUE);
    freerdp_settings_set_bool(s, FreeRDP_SoftwareGdi, TRUE);
    // Ask the server to skip expensive decorative redraws that add no useful
    // content (full-window drag contents, menu animations, cursor shadows).
    freerdp_settings_set_uint32(s, FreeRDP_PerformanceFlags,
        PERF_DISABLE_FULLWINDOWDRAG | PERF_DISABLE_MENUANIMATIONS | PERF_DISABLE_CURSOR_SHADOW);
    // Advertise remote pointer capability so the server sends cursor shape
    // updates (resize arrows, I-beam, etc.) rather than skipping them.
    freerdp_settings_set_bool(s, FreeRDP_ColorPointerFlag, TRUE);
    freerdp_settings_set_uint32(s, FreeRDP_PointerCacheSize, 20);
    freerdp_settings_set_uint32(s, FreeRDP_LargePointerFlag, 1);
    qDebug() << "[RDP] desktop=" << m_desktopSize << "scale=" << scale
             << "colorPtr=" << freerdp_settings_get_bool(s, FreeRDP_ColorPointerFlag)
             << "ptrCache=" << freerdp_settings_get_uint32(s, FreeRDP_PointerCacheSize);

    // Initialize GDI framebuffer now that the requested desktop size is set
    if (!gdi_init(instance, PIXEL_FORMAT_BGRX32)) {
        emit error("无法初始化 FreeRDP GDI 画布");
        goto cleanup;
    }

    if (!freerdp_connect(instance)) {
        UINT32 err = freerdp_get_last_error(instance->context);
        emit error(QString("RDP 连接失败: %1 (%2)")
                   .arg(freerdp_get_last_error_string(err))
                   .arg(freerdp_get_last_error_name(err)));
        goto cleanup;
    }
    if (!m_running) goto cleanup;
    emit connected(freerdp_settings_get_uint32(s, FreeRDP_DesktopWidth),
                   freerdp_settings_get_uint32(s, FreeRDP_DesktopHeight));

    while (m_running && !freerdp_shall_disconnect(instance)) {
        if (!freerdp_check_event_handles(instance->context)) {
            if (!m_running) break;
            UINT32 err = freerdp_get_last_error(instance->context);
            if (err)
                emit error(QString("RDP 连接中断: %1 (%2)")
                           .arg(freerdp_get_last_error_string(err))
                           .arg(freerdp_get_last_error_name(err)));
            else
                emit error("RDP 连接中断");
            break;
        }
        flushDirty();
        QList<InputEvt> evts;
        {
            QMutexLocker lk(&m_inputMutex);
            evts = m_inputQueue; m_inputQueue.clear();
        }
        for (const InputEvt &e : evts) {
            if (e.type == 1 && instance->input && instance->input->MouseEvent) {
                instance->input->MouseEvent(instance->input, e.flags, (UINT16)e.x, (UINT16)e.y);
            } else if (e.type == 2 && instance->input && instance->input->KeyboardEvent) {
                instance->input->KeyboardEvent(instance->input, e.flags, e.code);
            }
        }
        msleep(5);
    }

cleanup:
    c->worker = nullptr;
    if (m_instance) {
        freerdp_disconnect(instance);
        freerdp_context_free(instance);
        freerdp_free(instance);
        m_instance = nullptr;
    }
    m_running = false;
    emit finishedSession();
}

// ---------------- RdpCanvas ----------------

RdpCanvas::RdpCanvas(RdpWorker *worker, QWidget *parent)
    : QWidget(parent), m_worker(worker)
{
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setAttribute(Qt::WA_OpaquePaintEvent);
    setAttribute(Qt::WA_InputMethodEnabled, false);
}

void RdpCanvas::setFrame(const QImage &img)
{
    QSize oldSize = m_image.size();
    m_image = img;
    if (oldSize != img.size()) {
        // QScrollArea(widgetResizable=false) does not re-query sizeHint after
        // setWidget(), so explicitly resize the canvas to match the frame.
        resize(sizeHint());
        updateGeometry();
    }
    update();
}

// Apply only the changed pixels of a full frame; no full-frame copy or repaint.
void RdpCanvas::applyPatch(const QImage &patch, const QRect &rect)
{
    if (patch.isNull() || rect.isEmpty() || m_image.isNull()
        || patch.size() != rect.size()
        || rect.x() < 0 || rect.y() < 0
        || rect.right() >= m_image.width() || rect.bottom() >= m_image.height()
        || m_image.format() != QImage::Format_RGB32)
        return;
    const int bpl = rect.width() * 4;
    for (int y = 0; y < rect.height(); ++y)
        std::memcpy(m_image.scanLine(rect.y() + y) + rect.x() * 4,
                    patch.constScanLine(y), (size_t)bpl);

    QRectF r = imageRect();
    if (r.isEmpty() || r.width() <= 0 || r.height() <= 0) { update(); return; }
    const double sx = r.width() / m_image.width();
    const double sy = r.height() / m_image.height();
    const QRectF dirty(r.x() + rect.x() * sx, r.y() + rect.y() * sy,
                       rect.width() * sx, rect.height() * sy);
    update(dirty.adjusted(-1, -1, 1, 1).toRect());
}

void RdpCanvas::setViewMode(RdpViewMode mode)
{
    if (m_mode == mode) return;
    m_mode = mode;
    resize(sizeHint());
    updateGeometry();
    update();
}

void RdpCanvas::setViewportSize(const QSize &viewport)
{
    if (m_viewport == viewport) return;
    m_viewport = viewport;
    resize(sizeHint());
    updateGeometry();
    update();
}

void RdpCanvas::setRemoteCursor(const QImage &img, int hotX, int hotY)
{
    if (img.isNull()) {
        m_lastCursorImg = QImage();
        m_lastCursorHotX = m_lastCursorHotY = -1;
        unsetCursor();
        return;
    }
    // Ignore all-transparent pointer bitmaps (some RDP servers send one when
    // entering text fields); installing them would blank out the pointer.
    const bool visible = hasVisiblePixels(img);
    // Thin-skeleton pointers (I-beam, vertical/horizontal resize arrows,
    // crosshair) render unreliably from tiny custom pixmaps on X11 (blank /
    // unchanged arrow). Map them to Qt's native shapes so every state is crisp.
    Qt::CursorShape nativeShape = Qt::ArrowCursor;
    const bool isNative = visible && nativeCursorShape(img, nativeShape);
    qWarning() << "[RDPPTR] visible=" << visible << "native=" << isNative
               << "shape=" << (int)nativeShape << "size=" << img.size();
    if (!visible) return;
    if (isNative) {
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

void RdpCanvas::setCursorHidden()
{
    m_lastCursorImg = QImage();
    m_lastCursorHotX = m_lastCursorHotY = -1;
    setCursor(Qt::BlankCursor);
}

void RdpCanvas::setCursorDefault()
{
    m_lastCursorImg = QImage();
    m_lastCursorHotX = m_lastCursorHotY = -1;
    unsetCursor();
}

QSize RdpCanvas::sizeHint() const
{
    if (m_image.isNull()) return QSize(800, 600);
    const qreal dpr = devicePixelRatioF();
    const QSize logical(std::ceil(m_image.width() / dpr), std::ceil(m_image.height() / dpr));
    if (m_mode == RdpViewMode::FitWindow)
        return m_viewport.isValid() ? m_viewport : QSize(800, 600);
    // Exact1To1: when the frame fits in the viewport, expand the canvas to the
    // full viewport so QScrollArea never shows spurious scrollbars from 1px
    // rounding or layout margins. When larger, keep the exact logical size so
    // the user can scroll to reach every physical pixel.
    if (m_viewport.isValid() && logical.width() <= m_viewport.width() + 4
        && logical.height() <= m_viewport.height() + 4)
        return m_viewport;
    return logical;
}

QRectF RdpCanvas::imageRect() const
{
    if (m_image.isNull()) return QRectF();
    const qreal dpr = devicePixelRatioF();
    const QSizeF logicalImg(m_image.width() / dpr, m_image.height() / dpr);
    const QSizeF canvas(size());
    if (m_mode == RdpViewMode::Exact1To1) {
        // Exact 1:1 physical pixels, centered if the canvas is larger than the frame
        const qreal x = (canvas.width() - logicalImg.width()) / 2.0;
        const qreal y = (canvas.height() - logicalImg.height()) / 2.0;
        return QRectF(qMax(0.0, x), qMax(0.0, y), logicalImg.width(), logicalImg.height());
    }
    QSizeF scaled = logicalImg.scaled(canvas, Qt::KeepAspectRatio);
    return QRectF((canvas.width() - scaled.width()) / 2.0,
                  (canvas.height() - scaled.height()) / 2.0,
                  scaled.width(), scaled.height());
}

QRectF RdpCanvas::imageSourceRect(const QRect &clip) const
{
    QRectF r = imageRect();
    if (r.isEmpty() || r.width() <= 0 || r.height() <= 0) return QRectF();
    QRectF inter = r.intersected(QRectF(clip));
    if (inter.isEmpty()) return QRectF();
    const double sx = double(m_image.width()) / r.width();
    const double sy = double(m_image.height()) / r.height();
    return QRectF((inter.x() - r.x()) * sx, (inter.y() - r.y()) * sy,
                  inter.width() * sx, inter.height() * sy);
}

void RdpCanvas::paintEvent(QPaintEvent *e)
{
    QPainter p(this);
    const QRect clip = e ? e->rect() : rect();
    if (m_image.isNull()) {
        p.fillRect(clip, QColor(0x16, 0x1a, 0x22));
        p.setPen(QColor(0x9a, 0xa4, 0xb4));
        p.drawText(clip, Qt::AlignCenter, "正在建立 RDP 会话...");
        return;
    }
    p.fillRect(clip, QColor(0x0b, 0x0d, 0x12));
    QRectF target = imageRect();
    QRectF src = imageSourceRect(clip);
    if (src.isEmpty()) return;
    QRectF dst = target.intersected(QRectF(clip));
    // Exact 1:1 physical mapping -> no resampling; smooth only when fitting
    p.setRenderHint(QPainter::SmoothPixmapTransform, m_mode == RdpViewMode::FitWindow);
    p.drawImage(dst, m_image, src);
}

QPointF RdpCanvas::toRemote(const QPoint &pos) const
{
    if (m_image.isNull()) return QPointF(0, 0);
    QRectF r = imageRect();
    if (r.width() <= 0 || r.height() <= 0) return QPointF(0, 0);
    double sx = double(m_image.width()) / r.width();
    double sy = double(m_image.height()) / r.height();
    return QPointF((pos.x() - r.x()) * sx, (pos.y() - r.y()) * sy);
}

void RdpCanvas::sendAt(const QPoint &pos, quint16 flags)
{
    if (!m_worker) return;
    QPointF r = toRemote(pos);
    int rx = qBound(0, (int)std::round(r.x()), qMax(0, m_image.width() - 1));
    int ry = qBound(0, (int)std::round(r.y()), qMax(0, m_image.height() - 1));
    m_worker->sendPointer(rx, ry, flags);
}

static quint16 mouseButtonFlag(Qt::MouseButton b)
{
    switch (b) {
    case Qt::LeftButton:   return PTR_FLAGS_BUTTON1;
    case Qt::RightButton:  return PTR_FLAGS_BUTTON2;
    case Qt::MiddleButton: return PTR_FLAGS_BUTTON3;
    default:               return 0;
    }
}

void RdpCanvas::mousePressEvent(QMouseEvent *e)
{
    setFocus();
    quint16 btn = mouseButtonFlag(e->button());
    if (!btn) { e->accept(); return; }
    m_buttonMask |= btn;
    // RDP button PDU must NOT carry PTR_FLAGS_MOVE (server ignores button bits otherwise)
    sendAt(e->pos(), PTR_FLAGS_DOWN | btn);
    e->accept();
}

void RdpCanvas::mouseReleaseEvent(QMouseEvent *e)
{
    quint16 btn = mouseButtonFlag(e->button());
    if (!btn) { e->accept(); return; }
    m_buttonMask &= ~btn;
    sendAt(e->pos(), btn);
    e->accept();
}

void RdpCanvas::mouseMoveEvent(QMouseEvent *e)
{
    sendAt(e->pos(), PTR_FLAGS_MOVE | m_buttonMask);
    e->accept();
}

void RdpCanvas::wheelEvent(QWheelEvent *e)
{
    int delta = e->angleDelta().y();
    if (delta == 0) { e->accept(); return; }
    quint16 flags = PTR_FLAGS_WHEEL
                  | (delta < 0 ? PTR_FLAGS_WHEEL_NEGATIVE : 0)
                  | (quint16)(qMin(qAbs(delta), (int)WheelRotationMask) & WheelRotationMask);
    sendAt(e->pos(), flags);
    e->accept();
}

quint16 RdpCanvas::qtKeyToScancode(QKeyEvent *e, bool &extended)
{
    extended = false;
    DWORD sc = 0;
    DWORD kc = (DWORD)e->nativeScanCode();
    if (kc > 0)
        sc = freerdp_keyboard_get_rdp_scancode_from_x11_keycode(kc);
    if (sc == 0 || sc == RDP_SCANCODE_UNKNOWN)
        return 0;
    extended = RDP_SCANCODE_EXTENDED(sc) ? true : false;
    return (quint16)RDP_SCANCODE_CODE(sc);
}

void RdpCanvas::keyPressEvent(QKeyEvent *e)
{
    bool ext = false;
    quint16 sc = qtKeyToScancode(e, ext);
    if (sc) {
        quint16 flags = (quint16)(KBD_FLAGS_DOWN | (ext ? KBD_FLAGS_EXTENDED : 0));
        m_worker->sendKey(flags, sc);
        e->accept();
    } else {
        QWidget::keyPressEvent(e);
    }
}

void RdpCanvas::keyReleaseEvent(QKeyEvent *e)
{
    bool ext = false;
    quint16 sc = qtKeyToScancode(e, ext);
    if (sc) {
        quint16 flags = (quint16)(KBD_FLAGS_RELEASE | (ext ? KBD_FLAGS_EXTENDED : 0));
        m_worker->sendKey(flags, sc);
        e->accept();
    } else {
        QWidget::keyReleaseEvent(e);
    }
}

// ---------------- RdpWidget ----------------

RdpWidget::RdpWidget(const Session &s, QWidget *parent)
    : QWidget(parent), m_session(s)
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    m_bar = new QWidget(this);
    auto *barLayout = new QHBoxLayout(m_bar);
    barLayout->setContentsMargins(8, 0, 8, 0);
    barLayout->setSpacing(8);
    m_status = new QLabel(QString("连接中 RDP %1:%2 ...").arg(s.host).arg(s.port), m_bar);
    m_status->setObjectName("statusBar");
    m_exactBtn = new QPushButton("1:1 点对点", m_bar);
    m_exactBtn->setObjectName("rdpBarBtn");
    m_exactBtn->setFixedHeight(28);
    m_exactBtn->setToolTip("按物理像素 1:1 显示远程桌面（无缩放，超出窗口可滚动）");
    m_fitBtn = new QPushButton("适应窗口", m_bar);
    m_fitBtn->setObjectName("rdpBarBtn");
    m_fitBtn->setFixedHeight(28);
    m_fitBtn->setToolTip("等比缩放远程桌面以完整铺满当前窗口");
    m_fsBtn = new QPushButton("全屏", m_bar);
    m_fsBtn->setObjectName("rdpBarBtn");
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

    connect(m_exactBtn, &QPushButton::clicked, this, [this](){ setMode(RdpViewMode::Exact1To1); });
    connect(m_fitBtn, &QPushButton::clicked, this, [this](){ setMode(RdpViewMode::FitWindow); });
    connect(m_fsBtn, &QPushButton::clicked, this, [this](){
        if (m_fullScreen) exitTrueFullScreen();
        else enterTrueFullScreen();
    });

    m_hoverTimer = new QTimer(this);
    m_hoverTimer->setInterval(40);
    connect(m_hoverTimer, &QTimer::timeout, this, &RdpWidget::onHoverTick);
    m_dwellTimer = new QTimer(this);
    m_dwellTimer->setSingleShot(true);
    connect(m_dwellTimer, &QTimer::timeout, this, &RdpWidget::showHud);
    m_resizeTimer = new QTimer(this);
    m_resizeTimer->setSingleShot(true);
    connect(m_resizeTimer, &QTimer::timeout, this, &RdpWidget::onAdaptiveResizeTimeout);
    buildHud();
}

RdpWidget::~RdpWidget()
{
    if (m_worker) { m_worker->stop(); m_worker->wait(3000); }
    delete m_hud;
    m_hud = nullptr;
}

void RdpWidget::buildHud()
{
    // Qt::Popup grabs pointer/keyboard while shown, so clicks on the HUD are
    // delivered to it instead of passing through to the fullscreen canvas
    // (observed on DDE where a non-activating Qt::Tool window lets clicks
    // reach the window underneath).
    m_hud = new QFrame(nullptr, Qt::Popup | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    m_hud->setObjectName("rdpHud");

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
        setMode(RdpViewMode::Exact1To1);
        hideHud();
        m_hudSuppressed = true;
        restoreCanvasFocus();
    });
    connect(m_hudFitBtn, &QPushButton::clicked, this, [this](){
        setMode(RdpViewMode::FitWindow);
        hideHud();
        m_hudSuppressed = true;
        restoreCanvasFocus();
    });
    connect(exitBtn, &QPushButton::clicked, this, &RdpWidget::exitTrueFullScreen);
}

void RdpWidget::showEvent(QShowEvent *e)
{
    QWidget::showEvent(e);
    if (!m_started) {
        m_started = true;
        QWidget *top = window();
        if (top && top != this) top->installEventFilter(this);
        if (m_session.rdpAutoFullScreen) {
            // Enter fullscreen first so the adaptive window size negotiates once
            QTimer::singleShot(0, this, &RdpWidget::enterTrueFullScreen);
            QTimer::singleShot(300, this, &RdpWidget::startConnection);
        } else {
            QTimer::singleShot(0, this, &RdpWidget::startConnection);
        }
    }
}

bool RdpWidget::eventFilter(QObject *obj, QEvent *e)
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

void RdpWidget::resizeEvent(QResizeEvent *e)
{
    QWidget::resizeEvent(e);
    syncCanvasGeometry();
    if (m_session.rdpAdaptWindow && m_worker && !m_errorState)
        m_resizeTimer->start(700); // debounce re-negotiation on window resize
}

void RdpWidget::syncCanvasGeometry()
{
    if (!m_scroll || !m_canvas) return;
    const qreal dpr = devicePixelRatioF();
    // maximumViewportSize() is the viewport size with scrollbars hidden; using it
    // avoids a feedback loop where adding a scrollbar shrinks the viewport.
    const QSize vp = m_scroll->maximumViewportSize();
    const QSize realVp = m_scroll->viewport()->size();
    const QSize frameLogical(m_lastFrameSize.isValid()
                             ? std::ceil(m_lastFrameSize.width() / dpr) : 800,
                             m_lastFrameSize.isValid()
                             ? std::ceil(m_lastFrameSize.height() / dpr) : 600);
    // Allow a few logical pixels of tolerance for DDE/window-manager rounding so
    // a frame matching the screen size never triggers scrollbars.
    const int tol = 4;
    const bool fits = m_mode == RdpViewMode::FitWindow
                      || (frameLogical.width() <= vp.width() + tol
                          && frameLogical.height() <= vp.height() + tol);
    m_scroll->setHorizontalScrollBarPolicy(fits ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAsNeeded);
    m_scroll->setVerticalScrollBarPolicy(fits ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAsNeeded);
    // Always size the canvas to the ACTUAL viewport: maximumViewportSize()
    // reserves scrollbar space even when policies are AlwaysOff, which leaves
    // a thin light-colored gap along the right/bottom edges in fullscreen.
    m_canvas->setViewportSize(realVp);
}

void RdpWidget::onAdaptiveResizeTimeout()
{
    if (m_session.rdpAdaptWindow && m_worker && !m_errorState) {
        QSize cur = configuredDesktopSize();
        if (m_worker->requestedSize() != cur) startConnection();
    }
}

QSize RdpWidget::configuredDesktopSize() const
{
    int w, h;
    if (m_session.rdpAdaptWindow) {
        // maximumViewportSize() is stable against scrollbar appear/disappear
        QSize vp = m_scroll ? m_scroll->maximumViewportSize() : QSize(1280, 800);
        const qreal dpr = devicePixelRatioF();
        w = (int)std::round(vp.width() * dpr);
        h = (int)std::round(vp.height() * dpr);
    } else {
        w = m_session.width > 0 ? m_session.width : 1280;
        h = m_session.height > 0 ? m_session.height : 800;
    }
    w = qBound(320, w, 3840) & ~1;
    h = qBound(240, h, 2560) & ~1;
    return QSize(w, h);
}

void RdpWidget::startConnection()
{
    // Bump generation FIRST so any queued error/finishedSession from a previous
    // worker (already posted before disconnect()) cannot pop up a stale
    // "连接中断" dialog over a freshly reconnected session.
    const quint64 gen = ++m_generation;
    auto alive = [this, gen]() { return gen == m_generation; };

    if (m_worker) {
        m_worker->stop();
        m_worker->wait(3000);
        delete m_worker;
        m_worker = nullptr;
    }
    if (m_canvas) {
        m_scroll->takeWidget();
        delete m_canvas;
        m_canvas = nullptr;
    }

    QSize desktop = configuredDesktopSize();
    m_lastFrameSize = QSize();
    m_errorState = false;
    m_disconnectDialogShown = false;
    if (m_status) m_status->setText(QString("正在连接 RDP %1:%2 ...")
                                        .arg(m_session.host).arg(m_session.port));
    qDebug() << "[RDP] startConnection desktop=" << desktop << "host=" << m_session.host;
    m_worker = new RdpWorker(m_session, desktop, this);
    m_canvas = new RdpCanvas(m_worker, m_scroll);
    m_canvas->setViewMode(m_mode);
    syncCanvasGeometry();

    connect(m_worker, &RdpWorker::connected, this, [this, alive](int w, int h) {
        if (alive()) onConnected(w, h);
    });
    connect(m_worker, &RdpWorker::fullFrame, this, [this, alive](const QImage &f) {
        if (alive()) onFullFrame(f);
    });
    connect(m_worker, &RdpWorker::framePatch, this, [this, alive](const QImage &p, const QRect &r) {
        if (alive()) onFramePatch(p, r);
    });
    connect(m_worker, &RdpWorker::cursorShape, m_canvas, &RdpCanvas::setRemoteCursor);
    connect(m_worker, &RdpWorker::cursorHidden, m_canvas, &RdpCanvas::setCursorHidden);
    connect(m_worker, &RdpWorker::cursorDefault, m_canvas, &RdpCanvas::setCursorDefault);
    connect(m_worker, &RdpWorker::error, this, [this, alive](const QString &m) {
        if (alive()) onError(m);
    });
    connect(m_worker, &RdpWorker::finishedSession, this, [this, alive]() {
        if (alive()) onFinished();
    });
    m_scroll->setWidget(m_canvas);
    m_worker->start();
}

void RdpWidget::updateStatus()
{
    QString mode = m_mode == RdpViewMode::Exact1To1 ? "1:1 点对点" : "适应窗口";
    QString res = m_lastFrameSize.isValid()
                  ? QString("(%1x%2)").arg(m_lastFrameSize.width()).arg(m_lastFrameSize.height())
                  : QString("(%1x%2)").arg(configuredDesktopSize().width())
                                      .arg(configuredDesktopSize().height());
    QString scale = (m_session.rdpDesktopScale > 100)
                    ? QString("缩放%1%").arg(m_session.rdpDesktopScale) : QString();
    m_status->setText(QString("RDP %1:%2 %3  %4  %5").arg(m_session.host).arg(m_session.port)
                      .arg(res, mode, scale));
    // Every mode button is an explicit action button: clicking it selects that
    // mode, and the active one is highlighted (toolbar + fullscreen HUD).
    for (QPushButton *b : {m_exactBtn, m_hudExactBtn, m_fitBtn, m_hudFitBtn}) {
        if (!b) continue;
        bool isExact = (b == m_exactBtn || b == m_hudExactBtn);
        bool active = isExact == (m_mode == RdpViewMode::Exact1To1);
        b->setProperty("active", active);
        b->style()->unpolish(b);
        b->style()->polish(b);
    }
}

void RdpWidget::onConnected(int w, int h)
{
    Q_UNUSED(w); Q_UNUSED(h);
    m_errorState = false;
    updateStatus();
    emit statusChanged("已连接");
}

void RdpWidget::onFullFrame(const QImage &f)
{
    if (f.isNull() || !m_canvas) return;
    m_canvas->setFrame(f);
    if (f.size() != m_lastFrameSize) {
        m_lastFrameSize = f.size();
        qDebug() << "[RDP] frame size=" << f.size();
        syncCanvasGeometry();
        if (!m_errorState) updateStatus();
    }
}

void RdpWidget::onFramePatch(const QImage &patch, const QRect &rect)
{
    if (m_canvas) m_canvas->applyPatch(patch, rect);
}

void RdpWidget::restoreLocalCursor()
{
    // FreeRDP can leave Qt::BlankCursor or a stale remote cursor shape on the
    // canvas when the peer drops; restore the local arrow across the tab so the
    // pointer stays visible over the desktop, tab bar and info bar.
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

void RdpWidget::beginClose()
{
    m_closing = true;
    ++m_generation; // invalidate any already-queued worker signals
    if (m_worker) disconnect(m_worker, nullptr, this, nullptr);
}

void RdpWidget::showDisconnectDialog(const QString &title, const QString &msg)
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
        if (m_status) m_status->setText("正在重新连接 RDP ...");
        emit statusChanged("正在重新连接");
        startConnection();
    } else {
        emit requestClose();
    }
}

void RdpWidget::onError(const QString &msg)
{
    m_errorState = true;
    m_status->setText("错误: " + msg);
    emit statusChanged(msg);
    showDisconnectDialog("远程桌面连接中断",
        QString("%1\n\n请选择「重连」重新连接，或「关闭」关闭此标签。").arg(msg));
}

void RdpWidget::onFinished()
{
    restoreLocalCursor();
    m_status->setText(m_status->text() + "  [会话已结束]");
    emit statusChanged("已断开");
}

void RdpWidget::setMode(RdpViewMode mode)
{
    m_mode = mode;
    if (m_canvas) m_canvas->setViewMode(m_mode);
    syncCanvasGeometry();
    updateStatus();
}

void RdpWidget::applyFullScreenUi(bool fs)
{
    m_fullScreen = fs;
    if (m_bar) m_bar->setVisible(!fs);
    m_fsBtn->setText(fs ? "退出全屏" : "全屏");
    m_hoverTimer->stop();
    m_dwellTimer->stop();
    m_resizeTimer->stop();
    m_hudSuppressed = false;
    if (!fs) hideHud();
    else m_hoverTimer->start();
    // Chrome (menu/tabs/status) is hidden by MainWindow on the same event;
    // defer once so the viewport has its final full-screen size.
    syncCanvasGeometry();
    QTimer::singleShot(0, this, &RdpWidget::syncCanvasGeometry);
}

void RdpWidget::enterTrueFullScreen()
{
    QWidget *top = window();
    if (!top) return;
    emit immersiveChanged(true);
    if (!top->isFullScreen()) top->showFullScreen();
    applyFullScreenUi(true);
}

void RdpWidget::exitTrueFullScreen()
{
    QWidget *top = window();
    if (top && top->isFullScreen()) top->showNormal();
    applyFullScreenUi(false);
    emit immersiveChanged(false);
    restoreCanvasFocus();
}

void RdpWidget::restoreCanvasFocus()
{
    QWidget *top = window();
    if (top) top->activateWindow();
    if (m_canvas) m_canvas->setFocus();
}

void RdpWidget::onHoverTick()
{
    QScreen *scr = QGuiApplication::primaryScreen();
    if (!scr) return;
    QRect g = scr->geometry();
    int zoneH = qMax(24, (int)std::round(g.height() * 0.04)); // top 4%
    int zoneW = (int)std::round(g.width() * 0.30);            // middle 30%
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

void RdpWidget::showHud()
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

void RdpWidget::hideHud()
{
    if (m_hud) m_hud->hide();
}
