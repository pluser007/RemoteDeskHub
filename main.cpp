#include "mainwindow.h"
#include <QApplication>
#include <QStyleFactory>
#include <QPalette>
#include <QColor>
#include <QIcon>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QDateTime>
#include <QMutex>
#include <QMutexLocker>
#include <QStandardPaths>
#include <cstdio>

// Mirror qWarning/qCritical to a file so cursor and VNC diagnostics are
// available even when the app is launched from a desktop shortcut (no tty).
static QString g_logPath;
static QMutex g_logMutex;
static void rdhMessageHandler(QtMsgType type, const QMessageLogContext &ctx, const QString &msg)
{
    Q_UNUSED(type);
    QMutexLocker lk(&g_logMutex);
    const QString line = QString("[%1] %2:%3 %4\n")
        .arg(QDateTime::currentDateTime().toString("MM-dd hh:mm:ss.zzz"))
        .arg(ctx.file ? ctx.file : "").arg(ctx.line).arg(msg);
    QFile f(g_logPath);
    if (f.open(QIODevice::Append | QIODevice::Text)) {
        f.write(line.toUtf8());
        f.close();
    }
    fprintf(stderr, "%s", line.toUtf8().constData());
}

int main(int argc, char *argv[])
{
    QApplication a(argc, argv);
    g_logPath = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/rdh-debug.log";
    {
        QDir().mkpath(QFileInfo(g_logPath).absolutePath());
        QFile f(g_logPath);
        if (f.exists() && f.size() > 512 * 1024) f.remove();
    }
    qInstallMessageHandler(rdhMessageHandler);
    a.setApplicationName("RemoteDeskHub");
    a.setOrganizationName("RemoteDeskHub");
    a.setApplicationVersion("1.0.5");
    a.setWindowIcon(QIcon(":/appicon.png"));

    // Light theme consistent with UOS/DDE; Chinese UI
    // DDE may run in a dark theme, so EVERY text role must be set explicitly:
    // otherwise ButtonText/MenuText stay light and become invisible on white QSS backgrounds.
    a.setStyle(QStyleFactory::create("Fusion"));
    QPalette pal = a.palette();
    const QColor ink(0x1f, 0x24, 0x2d);
    const QColor inkSoft(0x4b, 0x55, 0x63);
    pal.setColor(QPalette::Window, QColor(0xf5, 0xf6, 0xf8));
    pal.setColor(QPalette::Base, QColor(0xff, 0xff, 0xff));
    pal.setColor(QPalette::AlternateBase, QColor(0xf0, 0xf2, 0xf6));
    pal.setColor(QPalette::Text, ink);
    pal.setColor(QPalette::WindowText, ink);
    pal.setColor(QPalette::Button, QColor(0xff, 0xff, 0xff));
    pal.setColor(QPalette::ButtonText, ink);
    pal.setColor(QPalette::ToolTipText, QColor(0xff, 0xff, 0xff));
    pal.setColor(QPalette::ToolTipBase, QColor(0x2b, 0x30, 0x3a));
    pal.setColor(QPalette::Highlight, QColor(0x2d, 0x7f, 0xf9));
    pal.setColor(QPalette::HighlightedText, QColor(0xff, 0xff, 0xff));
    pal.setColor(QPalette::Link, QColor(0x2d, 0x7f, 0xf9));
    pal.setColor(QPalette::Light, QColor(0xff, 0xff, 0xff));
    pal.setColor(QPalette::Midlight, QColor(0xf0, 0xf2, 0xf6));
    pal.setColor(QPalette::Mid, QColor(0xd5, 0xda, 0xe2));
    pal.setColor(QPalette::Dark, QColor(0xb8, 0xc0, 0xcc));
    pal.setColor(QPalette::Shadow, QColor(0x90, 0x9a, 0xaa));
    pal.setColor(QPalette::Disabled, QPalette::WindowText, inkSoft);
    pal.setColor(QPalette::Disabled, QPalette::Text, inkSoft);
    pal.setColor(QPalette::Disabled, QPalette::ButtonText, inkSoft);
    a.setPalette(pal);

    QString qss =
        "QMainWindow, QWidget#launcher { background: #f5f6f8; color: #1f242d; }"
        "QMenuBar, QToolBar { background: #ffffff; color: #1f242d; border-bottom: 1px solid #e2e5ea; }"
        "QMenuBar::item { background: transparent; color: #1f242d; padding: 5px 12px; }"
        "QMenuBar::item:selected { background: #dbe8ff; color: #1f242d; }"
        "QWidget#appTitleBar { background: #ffffff; color: #1f242d; border-bottom: 1px solid #d5dae2; }"
        "QWidget#appTitleBar QMenuBar { background: transparent; border: none; }"
        "QWidget#appTitleBar QMenuBar::item { padding: 6px 10px 3px 10px; }"
        "QLabel#appTitleLabel { color: #1f242d; font-size: 13px; font-weight: bold; }"
        "QToolButton#titleBtn, QToolButton#titleBtnClose { background: transparent; color: #4b5563;"
        " border: none; border-radius: 0; padding: 0; width: 36px; height: 34px; font-size: 14px; }"
        "QToolButton#titleBtn:hover { background: #e8edf5; color: #1f242d; }"
        "QToolButton#titleBtnClose:hover { background: #e5484d; color: #ffffff; }"
        "QMenu { background: #ffffff; color: #1f242d; border: 1px solid #d5dae2; padding: 4px; }"
        "QMenu::item { background: transparent; color: #1f242d; padding: 6px 24px; }"
        "QMenu::item:selected { background: #2d7ff9; color: #ffffff; }"
        "QMenu::separator { height: 1px; background: #e2e5ea; margin: 4px 8px; }"
        "QToolBar { spacing: 6px; padding: 4px 8px; }"
        "QToolButton { color: #1f242d; padding: 5px 10px; border-radius: 5px; }"
        "QToolButton:hover { background: #e8eefc; }"
        "QTreeWidget { border: 1px solid #dfe3ea; border-radius: 6px; background: #ffffff; color: #1f242d; }"
        "QTreeWidget::item { padding: 5px 4px; color: #1f242d; }"
        "QTreeWidget::item:selected { background: #dbe8ff; color: #123; }"
        "QLineEdit, QSpinBox, QComboBox { border: 1px solid #d5dae2; border-radius: 5px; padding: 5px 7px; background: #ffffff; color: #1f242d; }"
        "QLineEdit:focus, QSpinBox:focus, QComboBox:focus { border: 1px solid #2d7ff9; }"
        "QPushButton { border: 1px solid #d5dae2; border-radius: 5px; padding: 5px 12px; background: #ffffff; color: #1f242d; }"
        "QPushButton:hover { background: #eef3ff; border-color: #9dbdf8; }"
        "QPushButton:pressed { background: #dbe8ff; }"
        "QPushButton#rdpBarBtn, QPushButton#vncBarBtn { padding: 2px 10px; font-size: 13px; }"
        "QPushButton#rdpBarBtn[active=\"true\"], QPushButton#vncBarBtn[active=\"true\"]"
        " { background: #2d7ff9; color: #ffffff; border-color: #2d7ff9; }"
        "QPushButton#rdpBarBtn[active=\"true\"]:hover, QPushButton#vncBarBtn[active=\"true\"]:hover"
        " { background: #1f6fe5; }"
        "QScrollArea { background: #0b0d12; }"
        "QFrame#rdpHud, QFrame#vncHud { background: #1c2028; border: 1px solid #3a4354; border-radius: 8px; }"
        "QFrame#rdpHud QPushButton, QFrame#vncHud QPushButton { background: transparent; color: #eef2f8; border: none;"
        " border-radius: 5px; padding: 6px 12px; font-size: 13px; }"
        "QFrame#rdpHud QPushButton:hover, QFrame#vncHud QPushButton:hover { background: #333b4a; }"
        "QFrame#rdpHud QPushButton[active=\"true\"], QFrame#vncHud QPushButton[active=\"true\"]"
        " { background: #2d7ff9; color: #ffffff; }"
        "QLabel#hudTitle { color: #a9b4c6; padding: 0 6px 0 12px; font-size: 12px; }"
        "QTabWidget::pane { border: 1px solid #dfe3ea; background: #ffffff; top: -1px; }"
        "QTabWidget[immersive=\"true\"]::pane { border: none; background: #0b0d12; top: 0px; }"
        "QTabBar::tab { padding: 7px 14px; background: #eceff4; color: #4a5260; border: 1px solid #dfe3ea; border-bottom: none; border-top-left-radius: 5px; border-top-right-radius: 5px; }"
        "QTabBar::tab:selected { background: #ffffff; color: #1f2430; font-weight: bold; }"
        "QLabel { color: #1f242d; }"
        "QLabel#statusBar { background: #eef1f6; color: #4b5563; padding: 4px 10px; border-top: 1px solid #dfe3ea; }"
        "QGroupBox { margin-top: 10px; border: 1px solid #dfe3ea; border-radius: 6px; padding: 8px; color: #1f242d; }"
        "QGroupBox::title { subcontrol-origin: margin; left: 10px; padding: 0 4px; color: #1f242d; }"
        "QCheckBox, QRadioButton { color: #1f242d; }"
        "QDialog { background: #f5f6f8; color: #1f242d; }"
        "QMessageBox { background: #ffffff; color: #1f242d; }"
        "QWidget#launcher { border: 1px solid #c3ccd8; border-radius: 8px; color: #1f242d; }"
        "QLineEdit:disabled, QSpinBox:disabled, QComboBox:disabled, QPlainTextEdit:disabled"
        " { background: #eef0f4; color: #9aa3b0; border-color: #dfe3ea; }"
        "QLabel:disabled, QCheckBox:disabled, QRadioButton:disabled { color: #9aa3b0; }";
    a.setStyleSheet(qss);

    MainWindow w;
    w.show();
    return a.exec();
}
