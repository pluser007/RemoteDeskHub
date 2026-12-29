#ifndef RDPWIDGET_H
#define RDPWIDGET_H

#include "session.h"
#include <QWidget>
#include <QThread>
#include <QImage>
#include <QRegion>
#include <QMutex>
#include <QScrollArea>
#include <QTimer>

typedef struct rdp_context rdpContext;
typedef struct rdp_freerdp freerdp;

class QFrame;
class QLabel;
class QPushButton;
class RdpCanvas;

class RdpWorker : public QThread
{
    Q_OBJECT
public:
    RdpWorker(const Session &s, const QSize &desktopSize, QObject *parent = nullptr);
    ~RdpWorker() override;
    void stop();
    void sendPointer(int x, int y, quint16 flags);
    void sendKey(quint16 flags, quint16 scancode);
    QSize requestedSize() const { return m_desktopSize; }

    // Called from the FreeRDP render thread (rdpEndPaint) to accumulate dirty
    // rectangles; flushed once per event-loop turn by flushDirty().
    void addDirtyRect(int x, int y, int w, int h);
    void markDirtyFull();
    void flushDirty();

signals:
    void connected(int width, int height);
    void fullFrame(const QImage &frame);
    void framePatch(const QImage &patch, const QRect &rect);
    void cursorShape(const QImage &img, int hotX, int hotY);
    void cursorHidden();
    void cursorDefault();
    void error(const QString &msg);
    void finishedSession();

protected:
    void run() override;

private:
    Session m_session;
    QSize m_desktopSize;
    volatile bool m_running = false;
    freerdp *m_instance = nullptr;
    QRegion m_pendingDirty;   // only touched on the worker thread
    bool m_dirtyFull = false;
    QSize m_bufferSize;       // size of the last full frame delivered
    QMutex m_inputMutex;
    struct InputEvt { int type; int x, y; quint16 flags, code; };
    QList<InputEvt> m_inputQueue;
};

enum class RdpViewMode { Exact1To1, FitWindow };

// Renders the remote framebuffer either at exact physical 1:1 pixels
// (no HiDPI interpolation) or aspect-preserving fit, and maps mouse coords.
class RdpCanvas : public QWidget
{
    Q_OBJECT
public:
    explicit RdpCanvas(RdpWorker *worker, QWidget *parent = nullptr);
    void setFrame(const QImage &img);
    void applyPatch(const QImage &patch, const QRect &rect);
    void setViewMode(RdpViewMode mode);
    void setViewportSize(const QSize &viewport);
    QSize sizeHint() const override;

public slots:
    void setRemoteCursor(const QImage &img, int hotX, int hotY);
    void setCursorHidden();
    void setCursorDefault();

protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void wheelEvent(QWheelEvent *) override;
    void keyPressEvent(QKeyEvent *) override;
    void keyReleaseEvent(QKeyEvent *) override;

private:
    static quint16 qtKeyToScancode(QKeyEvent *e, bool &extended);
    void sendAt(const QPoint &pos, quint16 flags);
    QPointF toRemote(const QPoint &pos) const;
    QRectF imageRect() const; // logical rect where the image is drawn
    QRectF imageSourceRect(const QRect &clip) const;

    RdpWorker *m_worker = nullptr;
    RdpViewMode m_mode = RdpViewMode::Exact1To1;
    QSize m_viewport;
    QImage m_image; // owned exclusively by the GUI thread
    QImage m_lastCursorImg;
    int m_lastCursorHotX = -1;
    int m_lastCursorHotY = -1;
    quint16 m_buttonMask = 0; // PTR_FLAGS_BUTTON* held (no PTR_FLAGS_DOWN)
};

class RdpWidget : public QWidget
{
    Q_OBJECT
public:
    explicit RdpWidget(const Session &s, QWidget *parent = nullptr);
    ~RdpWidget() override;
    void beginClose(); // silence pending worker signals before tab removal

signals:
    void statusChanged(const QString &status);
    void immersiveChanged(bool immersive);
    void requestClose();

protected:
    void showEvent(QShowEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    bool eventFilter(QObject *obj, QEvent *e) override;

private slots:
    void startConnection();
    void onConnected(int w, int h);
    void onFullFrame(const QImage &frame);
    void onFramePatch(const QImage &patch, const QRect &rect);
    void onError(const QString &msg);
    void onFinished();
    void setMode(RdpViewMode mode);
    void enterTrueFullScreen();
    void exitTrueFullScreen();
    void onHoverTick();
    void showHud();
    void onAdaptiveResizeTimeout();

private:
    void updateStatus();
    QSize configuredDesktopSize() const;
    void syncCanvasGeometry();
    void applyFullScreenUi(bool fs);
    void restoreCanvasFocus();
    void restoreLocalCursor();
    void showDisconnectDialog(const QString &title, const QString &msg);
    void hideHud();
    void buildHud();

    Session m_session;
    RdpWorker *m_worker = nullptr;
    QWidget *m_bar = nullptr;
    QLabel *m_status = nullptr;
    QPushButton *m_exactBtn = nullptr;
    QPushButton *m_fitBtn = nullptr;
    QPushButton *m_fsBtn = nullptr;
    QScrollArea *m_scroll = nullptr;
    RdpCanvas *m_canvas = nullptr;
    RdpViewMode m_mode = RdpViewMode::Exact1To1;
    QSize m_lastFrameSize;
    bool m_started = false;
    bool m_errorState = false;
    bool m_disconnectDialogShown = false;
    quint64 m_generation = 0;   // invalidates queued signals from a previous worker
    bool m_closing = false;     // suppress dialogs while the tab is being closed
    bool m_fullScreen = false;
    bool m_hudSuppressed = false;

    // True-fullscreen top-center HUD (shown after 0.5s dwell in trigger zone)
    QFrame *m_hud = nullptr;
    QPushButton *m_hudExactBtn = nullptr;
    QPushButton *m_hudFitBtn = nullptr;
    QTimer *m_hoverTimer = nullptr;
    QTimer *m_dwellTimer = nullptr;
    QTimer *m_resizeTimer = nullptr;
};

#endif // RDPWIDGET_H
