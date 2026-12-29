#ifndef VNCWIDGET_H
#define VNCWIDGET_H

#include "session.h"
#include <QWidget>
#include <QThread>
#include <QImage>
#include <QMutex>
#include <QScrollArea>
#include <QTimer>

struct _rfbClient;
typedef struct _rfbClient rfbClient;

class QFrame;
class QLabel;
class QPushButton;

class VncWorker : public QThread
{
    Q_OBJECT
public:
    explicit VncWorker(const Session &s, QObject *parent = nullptr);
    ~VncWorker() override;
    void stop();
    void sendPointer(int x, int y, int buttonMask);
    void sendKey(unsigned int keysym, bool down);
    QImage grabFrame();
    void captureClientFrame(rfbClient *cl);
    QString vncPassword() const { return m_vncPassword; }

signals:
    void tunnelEstablished(int localPort);
    void connectionDropped(const QString &reason);
    void reconnecting(int attempt);
    void connected(int width, int height);
    void frameUpdated(int x, int y, int w, int h);
    void cursorShape(const QImage &img, int hotX, int hotY);
    void error(const QString &msg);
    void finishedSession();

protected:
    void run() override;

private:
    Session m_session;
    QString m_vncPassword;
    volatile bool m_running = false;
    rfbClient *m_client = nullptr;
    QMutex m_clientMutex;              // guards m_client / m_client->sock against stop()
    QMutex m_frameMutex;
    QImage m_frame;
    QMutex m_inputMutex;
    struct InputEvt { int type; int x, y, mask; unsigned int keysym; bool down; };
    QList<InputEvt> m_inputQueue;
};

enum class VncViewMode { Exact1To1, FitWindow };

// Renders the remote framebuffer at exact physical 1:1 pixels or aspect-preserving
// fit (with scrolling when 1:1 exceeds the viewport), and maps input coordinates.
class VncCanvas : public QWidget
{
    Q_OBJECT
public:
    explicit VncCanvas(VncWorker *worker, QWidget *parent = nullptr);
    void setFrame(const QImage &img);
    void setViewMode(VncViewMode mode);
    void setViewportSize(const QSize &viewport);
    QSize sizeHint() const override;

public slots:
    void setCursorHidden();
    void setCursorDefault();
    void setRemoteCursor(const QImage &img, int hotX, int hotY);
    void resetButtons();

protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void keyPressEvent(QKeyEvent *) override;
    void keyReleaseEvent(QKeyEvent *) override;

private:
    static unsigned int qtKeyToKeysym(int key, const QString &text,
                                      Qt::KeyboardModifiers mods = Qt::NoModifier);
    void sendAt(const QPoint &pos, int buttonMask);
    QPointF toRemote(const QPoint &pos) const;
    QRectF imageRect() const;

    VncWorker *m_worker = nullptr;
    VncViewMode m_mode = VncViewMode::FitWindow;
    QSize m_viewport;
    QImage m_image;
    mutable QMutex m_imageMutex;
    QImage m_lastCursorImg;
    int m_lastCursorHotX = -1;
    int m_lastCursorHotY = -1;
    int m_buttonMask = 0;
};

class VncWidget : public QWidget
{
    Q_OBJECT
public:
    explicit VncWidget(const Session &s, QWidget *parent = nullptr);
    ~VncWidget() override;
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
    void onTunnelEstablished(int localPort);
    void onConnectionDropped(const QString &reason);
    void onReconnecting(int attempt);
    void onConnected(int w, int h);
    void onFrameUpdated();
    void onError(const QString &msg);
    void onFinished();
    void setMode(VncViewMode mode);
    void enterTrueFullScreen();
    void exitTrueFullScreen();
    void onHoverTick();
    void showHud();

private:
    void updateStatus();
    void updateModeButtons();
    void syncCanvasGeometry();
    void applyFullScreenUi(bool fs);
    void restoreCanvasFocus();
    void restoreLocalCursor();
    void showDisconnectDialog(const QString &title, const QString &msg);
    void startConnection();
    void hideHud();
    void buildHud();

    Session m_session;
    VncWorker *m_worker = nullptr;
    QWidget *m_bar = nullptr;
    QLabel *m_status = nullptr;
    QPushButton *m_exactBtn = nullptr;
    QPushButton *m_fitBtn = nullptr;
    QPushButton *m_fsBtn = nullptr;
    QScrollArea *m_scroll = nullptr;
    VncCanvas *m_canvas = nullptr;
    VncViewMode m_mode = VncViewMode::FitWindow;
    QSize m_frameSize;
    QSize m_reportedSize;
    int m_tunnelPort = 0;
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
};

#endif // VNCWIDGET_H
