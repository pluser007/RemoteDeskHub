#include "mainwindow.h"
#include "sessioneditor.h"
#include "dataexportdialog.h"
#include "dataio.h"
#include "sshwidget.h"
#include "vncwidget.h"
#include "rdpwidget.h"

#include <QApplication>
#include <QScreen>
#include <QFileDialog>
#include <QDir>
#include <QStandardPaths>
#include <QSplitter>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QTabBar>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QTabWidget>
#include <QLineEdit>
#include <QLabel>
#include <QPushButton>
#include <QMenu>
#include <QMenuBar>
#include <QSystemTrayIcon>
#include <QIcon>
#include <QPixmap>
#include <QPainter>
#include <QMessageBox>
#include <QCloseEvent>
#include <QDateTime>
#include <QKeyEvent>
#include <QSet>
#include <QHeaderView>
#include <QStyle>
#include <QMenuBar>
#include <QToolButton>
#include <QMouseEvent>
#include <QEvent>
#include <QCursor>
#include <QDialog>
#include <QInputDialog>
#include <QDebug>
#include <dlfcn.h>
#include <pwd.h>
#include <unistd.h>
#include <cstdlib>
#include <cstring>

// --- Current-user password verification via PAM (dlopen, no -lpam build dep) ---
struct RhPamMessage { int msg_style; const char *msg; };
struct RhPamResponse { char *resp; int resp_retcode; };
struct RhPamConv {
    int (*conv)(int, const struct RhPamMessage **, struct RhPamResponse **, void *);
    void *appdata_ptr;
};
typedef int (*RhPamStartFn)(const char *, const char *, const struct RhPamConv *, void **);
typedef int (*RhPamAuthFn)(void *, int);
typedef int (*RhPamEndFn)(void *, int);

static QByteArray g_rhPamPassword;
static int rhPamConv(int num_msg, const struct RhPamMessage **msg,
                     struct RhPamResponse **resp, void *appdata)
{
    Q_UNUSED(appdata);
    struct RhPamResponse *r = (struct RhPamResponse *)calloc(num_msg, sizeof(*r));
    if (!r) return 19; // PAM_CONV_ERR
    for (int i = 0; i < num_msg; ++i) {
        if (msg[i]->msg_style == 1 /* PAM_PROMPT_ECHO_OFF */ ||
            msg[i]->msg_style == 2 /* PAM_PROMPT_ECHO_ON */) {
            r[i].resp = strdup(g_rhPamPassword.constData());
            r[i].resp_retcode = 0;
        }
    }
    *resp = r;
    return 0; // PAM_SUCCESS
}

static bool verifyCurrentUserPassword(QWidget *parent, const QString &action)
{
    struct passwd *pw = getpwuid(getuid());
    QString user = pw ? QString::fromLocal8Bit(pw->pw_name)
                      : QString::fromLocal8Bit(qgetenv("USER"));
    if (user.isEmpty()) {
        QMessageBox::warning(parent, "身份验证", "无法确定当前用户，操作已取消。");
        return false;
    }

    QDialog dlg(parent);
    dlg.setWindowTitle("身份验证");
    dlg.setMinimumWidth(340);
    auto *vl = new QVBoxLayout(&dlg);
    vl->addWidget(new QLabel(QString("执行「%1」需验证当前用户 %2 的密码：").arg(action, user), &dlg));
    auto *edit = new QLineEdit(&dlg);
    edit->setEchoMode(QLineEdit::Password);
    edit->setPlaceholderText("当前登录用户密码");
    vl->addWidget(edit);
    auto *hl = new QHBoxLayout();
    hl->addStretch(1);
    auto *bOk = new QPushButton("确定(&O)", &dlg);
    auto *bCancel = new QPushButton("取消(&C)", &dlg);
    hl->addWidget(bOk);
    hl->addWidget(bCancel);
    vl->addLayout(hl);
    QObject::connect(bOk, &QPushButton::clicked, &dlg, &QDialog::accept);
    QObject::connect(bCancel, &QPushButton::clicked, &dlg, &QDialog::reject);
    QObject::connect(edit, &QLineEdit::returnPressed, &dlg, &QDialog::accept);
    edit->setFocus();
    if (dlg.exec() != QDialog::Accepted) return false;

    g_rhPamPassword = edit->text().toLocal8Bit();
    if (g_rhPamPassword.isEmpty()) {
        QMessageBox::warning(parent, "身份验证", "密码不能为空，操作已取消。");
        return false;
    }

    void *h = dlopen("libpam.so.0", RTLD_LAZY);
    if (!h) {
        QMessageBox::warning(parent, "身份验证", "无法加载系统认证模块，操作已取消。");
        g_rhPamPassword.clear();
        return false;
    }
    auto pam_start_f = (RhPamStartFn)dlsym(h, "pam_start");
    auto pam_auth_f = (RhPamAuthFn)dlsym(h, "pam_authenticate");
    auto pam_end_f = (RhPamEndFn)dlsym(h, "pam_end");
    bool ok = false;
    if (pam_start_f && pam_auth_f && pam_end_f) {
        struct RhPamConv conv = { rhPamConv, nullptr };
        void *handle = nullptr;
        QByteArray userBytes = user.toLocal8Bit();
        const char *userC = pw ? pw->pw_name : userBytes.constData();
        int rc = pam_start_f("login", userC, &conv, &handle);
        if (rc == 0 && handle) {
            int a = pam_auth_f(handle, 0);
            pam_end_f(handle, a);
            ok = (a == 0); // PAM_SUCCESS
        }
    }
    dlclose(h);
    g_rhPamPassword.clear();
    if (!ok) {
        QMessageBox::warning(parent, "身份验证", "密码错误或无法通过系统验证，操作已取消。");
        return false;
    }
    return true;
}

static QIcon makeIcon(const QString &text, const QColor &bg)
{
    QPixmap pm(24, 24);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setBrush(bg);
    p.setPen(Qt::NoPen);
    p.drawRoundedRect(1, 1, 22, 22, 5, 5);
    p.setPen(QPen(Qt::white));
    QFont f = p.font(); f.setBold(true); f.setPointSize(8); p.setFont(f);
    p.drawText(pm.rect(), Qt::AlignCenter, text);
    return QIcon(pm);
}

// Custom frameless title row: [app icon] [menu bar] ... [centered title] ... [min/max/close]
// The menu bar is lifted one row up into the title bar, right next to the icon.
class TitleBar : public QWidget
{
public:
    explicit TitleBar(QWidget *parent = nullptr)
        : QWidget(parent)
    {
        setObjectName("appTitleBar");
        setAttribute(Qt::WA_StyledBackground, true);
        setFixedHeight(34);

        auto *hl = new QHBoxLayout(this);
        hl->setContentsMargins(6, 0, 0, 0);
        hl->setSpacing(2);

        auto *iconLabel = new QLabel(this);
        // Scale the 256x256 source directly in one smooth pass at the screen's
        // device pixel ratio; QIcon::pixmap(20,20) can go through an
        // intermediate size and look soft/blurry.
        const qreal dpr = (qApp->primaryScreen() ? qApp->primaryScreen()->devicePixelRatio() : 1.0);
        const int logical = 24;
        const int px = qMax(1, qRound(logical * dpr));
        QPixmap pm(":/appicon.png");
        pm = pm.scaled(QSize(px, px), Qt::KeepAspectRatio, Qt::SmoothTransformation);
        pm.setDevicePixelRatio(dpr);
        iconLabel->setPixmap(pm);
        iconLabel->setFixedWidth(30);
        iconLabel->setAlignment(Qt::AlignCenter);
        iconLabel->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        hl->addWidget(iconLabel);

        m_menuBar = new QMenuBar(this);
        m_menuBar->setNativeMenuBar(false);
        hl->addWidget(m_menuBar);

        hl->addStretch(1);

        auto *btnMin = new QToolButton(this);
        btnMin->setObjectName("titleBtn");
        btnMin->setText("─");
        btnMin->setToolTip("最小化");
        auto *btnMax = new QToolButton(this);
        btnMax->setObjectName("titleBtn");
        btnMax->setText("□");
        btnMax->setToolTip("最大化");
        m_btnMax = btnMax;
        auto *btnTray = new QToolButton(this);
        btnTray->setObjectName("titleBtn");
        btnTray->setText("↓");
        btnTray->setToolTip("最小化到托盘（桌面右下角图标）");
        auto *btnClose = new QToolButton(this);
        btnClose->setObjectName("titleBtnClose");
        btnClose->setText("×");
        btnClose->setToolTip("关闭并退出");
        hl->addWidget(btnMin);
        hl->addWidget(btnMax);
        hl->addWidget(btnTray);
        hl->addWidget(btnClose);

        connect(btnMin, &QToolButton::clicked, this, [this](){ window()->showMinimized(); });
        connect(btnMax, &QToolButton::clicked, this, [this](){ toggleMaximize(); });
        connect(btnTray, &QToolButton::clicked, this, [this](){ window()->hide(); });
        connect(btnClose, &QToolButton::clicked, this, [this](){ window()->close(); });

        m_title = new QLabel("RemoteDeskHub", this);
        m_title->setObjectName("appTitleLabel");
        m_title->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        m_title->adjustSize();
    }

    QMenuBar *menuBar() const { return m_menuBar; }
    void syncMaxButton()
    {
        if (!m_btnMax) return;
        const bool max = window() && window()->isMaximized();
        m_btnMax->setText(max ? "❐" : "□");
        m_btnMax->setToolTip(max ? "还原" : "最大化");
    }
    void toggleMaximize()
    {
        if (!window()) return;
        if (window()->isMaximized()) window()->showNormal();
        else window()->showMaximized();
        syncMaxButton();
    }

protected:
    void resizeEvent(QResizeEvent *e) override
    {
        QWidget::resizeEvent(e);
        // Center the program name across the whole title row.
        m_title->adjustSize();
        m_title->move((width() - m_title->width()) / 2, (height() - m_title->height()) / 2);
    }

    void mousePressEvent(QMouseEvent *e) override
    {
        // A genuinely maximized frameless window must not be draggable:
        // calling window()->move() on it makes the WM drop the maximized state.
        if (e->button() == Qt::LeftButton && !(window() && window()->isMaximized())) {
            QWidget *c = childAt(e->pos());
            if (c && c != m_title && c != m_menuBar && !qobject_cast<QToolButton *>(c)) {
                m_dragActive = true;
                m_dragOffset = e->globalPos() - window()->pos();
            } else if (!c) {
                m_dragActive = true;
                m_dragOffset = e->globalPos() - window()->pos();
            }
        }
        QWidget::mousePressEvent(e);
    }
    void mouseMoveEvent(QMouseEvent *e) override
    {
        if (m_dragActive && (e->buttons() & Qt::LeftButton)
            && !(window() && window()->isMaximized()))
            window()->move(e->globalPos() - m_dragOffset);
        QWidget::mouseMoveEvent(e);
    }
    void mouseReleaseEvent(QMouseEvent *e) override
    {
        m_dragActive = false;
        QWidget::mouseReleaseEvent(e);
    }
    void mouseDoubleClickEvent(QMouseEvent *e) override
    {
        QWidget *c = childAt(e->pos());
        if (c == m_menuBar || qobject_cast<QToolButton *>(c)) return;
        toggleMaximize();
    }

private:
    QMenuBar *m_menuBar = nullptr;
    QToolButton *m_btnMax = nullptr;
    QLabel *m_title = nullptr;
    bool m_dragActive = false;
    QPoint m_dragOffset;
};

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
{
    setWindowTitle("RemoteDeskHub — 集成远程连接管理");
    setWindowFlags(Qt::FramelessWindowHint | Qt::WindowSystemMenuHint);
    resize(1280, 800);
    setMinimumSize(900, 600);

    // Frameless title row hosting icon + menu bar + centered program name + window buttons
    m_titleBar = new TitleBar(this);
    setMenuWidget(m_titleBar);
    QMenuBar *mb = m_titleBar->menuBar();

    // central splitter
    auto *splitter = new QSplitter(Qt::Horizontal, this);
    setCentralWidget(splitter);

    // left panel
    auto *left = new QWidget(splitter);
    m_leftPanel = left;
    auto *lv = new QVBoxLayout(left);
    lv->setContentsMargins(6, 6, 6, 6);
    lv->setSpacing(6);

    m_filter = new QLineEdit(left);
    m_filter->setPlaceholderText("筛选会话...");
    lv->addWidget(m_filter);

    m_tree = new QTreeWidget(left);
    m_tree->setHeaderHidden(true);
    m_tree->setRootIsDecorated(true);
    m_tree->setAlternatingRowColors(true);
    m_tree->setIndentation(14);
    m_tree->setIconSize(QSize(22, 22));
    lv->addWidget(m_tree, 1);

    auto *btnRow = new QHBoxLayout();
    auto *btnAdd = new QPushButton("+ 新建", left);
    auto *btnEdit = new QPushButton("编辑", left);
    auto *btnDel = new QPushButton("删除", left);
    btnRow->addWidget(btnAdd);
    btnRow->addWidget(btnEdit);
    btnRow->addWidget(btnDel);
    lv->addLayout(btnRow);

    // right panel
    auto *right = new QWidget(splitter);
    auto *rv = new QVBoxLayout(right);
    rv->setContentsMargins(0, 0, 0, 0);
    rv->setSpacing(0);
    m_tabs = new QTabWidget(right);
    m_tabs->setTabsClosable(true);
    m_tabs->setMovable(true);
    m_tabs->setDocumentMode(true);
    rv->addWidget(m_tabs, 1);

    splitter->setSizes({260, 1020});
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);

    // menu — first level: 会话 / 快速连接 / 帮助
    auto *sessionMenu = mb->addMenu("会话");
    sessionMenu->addAction("新建会话", this, &MainWindow::onAddSession, QKeySequence::New);
    sessionMenu->addAction("编辑选中会话", this, &MainWindow::onEditSession);
    sessionMenu->addAction("删除选中会话", this, &MainWindow::onDeleteSession);
    sessionMenu->addSeparator();
    m_historyMenu = sessionMenu->addMenu("历史连接");
    connect(m_historyMenu, &QMenu::aboutToShow, this, &MainWindow::rebuildHistoryMenu);
    sessionMenu->addAction("清空历史连接", this, [](){ SessionStore::instance().clearHistory(); });
    sessionMenu->addSeparator();
    sessionMenu->addAction("导入 1Remote 数据 (JSON)...", this, &MainWindow::onImport1Remote);
    sessionMenu->addAction("导出为 1Remote 数据 (JSON)...", this, &MainWindow::onExport1Remote);
    sessionMenu->addSeparator();
    sessionMenu->addAction("备份全部数据...", this, &MainWindow::onBackupData);
    sessionMenu->addAction("恢复数据备份...", this, &MainWindow::onRestoreData);
    sessionMenu->addSeparator();
    sessionMenu->addAction("退出", qApp, &QApplication::quit, QKeySequence::Quit);
    // 「快速连接」promoted to first level, replacing 「视图」
    // Alt+M is grabbed globally by UKUI/KWin ("Walk Through fullscreenWindows"),
    // so unify on Alt+Q across all machines.
    QAction *quickAct = mb->addAction("快速连接");
    quickAct->setShortcut(QKeySequence("Alt+Q"));
    quickAct->setShortcutContext(Qt::ApplicationShortcut);
    connect(quickAct, &QAction::triggered, this, &MainWindow::onQuickConnect);
    mb->addMenu("帮助")->addAction("关于 RemoteDeskHub", this, [this](){
        QMessageBox::about(this, "关于 RemoteDeskHub",
            "RemoteDeskHub — 集成远程连接管理客户端\n\n"
            "支持协议：SSH (内嵌终端 + SFTP)、VNC、RDP\n"
            "功能：会话分组、1Remote JSON 导入导出、整体备份恢复、AES-256-CBC 凭据加密、\n"
            "      快速连接 (Alt+Q)、分组管理、历史连接 (近期 10 条)\n\n"
            "支持的操作系统与 CPU 架构：\n"
            "  · UOS 桌面 20 / 银河麒麟 V10 SP1 —— 龙芯 3A6000 (LoongArch64)\n"
            "  · 银河麒麟 V10 SP1 —— 海光 C86 / x86_64 (AMD64)\n"
            "  · 银河麒麟 V10 SP1 —— 飞腾 / 鲲鹏 / 瑞芯微 等 (ARM64)\n\n"
            + QString("版本 %1").arg(QApplication::applicationVersion()));
    });

    connect(btnAdd, &QPushButton::clicked, this, &MainWindow::onAddSession);
    connect(btnEdit, &QPushButton::clicked, this, &MainWindow::onEditSession);
    connect(btnDel, &QPushButton::clicked, this, &MainWindow::onDeleteSession);
    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, &MainWindow::onSessionDoubleClicked);
    connect(m_tree, &QTreeWidget::itemActivated, this, &MainWindow::onSessionDoubleClicked);
    connect(m_filter, &QLineEdit::textChanged, this, [this](){ reloadSessions(); });
    connect(m_tabs, &QTabWidget::tabCloseRequested, this, &MainWindow::onTabClose);

    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_tree, &QTreeWidget::customContextMenuRequested,
            this, &MainWindow::onTreeContextMenu);
    m_tabs->tabBar()->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_tabs->tabBar(), &QTabBar::customContextMenuRequested,
            this, &MainWindow::onTabContextMenu);
    m_tabs->tabBar()->installEventFilter(this); // middle-click closes a connection tab

    // tray
    m_tray = new QSystemTrayIcon(QIcon(":/appicon.png"), this);
    auto *trayMenu = new QMenu(this);
    trayMenu->addAction("显示主窗口", this, [this](){ show(); raise(); activateWindow(); });
    trayMenu->addAction("快速连接", this, &MainWindow::onQuickConnect);
    trayMenu->addSeparator();
    trayMenu->addAction("退出", this, &QWidget::close);
    m_tray->setContextMenu(trayMenu);
    connect(m_tray, &QSystemTrayIcon::activated, this, &MainWindow::onTrayActivated);
    m_tray->show();

    reloadSessions();

    // seed demo session for this machine if DB empty
    if (m_sessions.isEmpty()) {
        Session s;
        s.name = "本机 SSH";
        s.protocol = Protocol::SSH;
        s.host = "127.0.0.1";
        s.port = 22;
        s.username = "";
        s.password = "";
        s.group = "默认分组";
        SessionStore::instance().add(s);
        reloadSessions();
    }
}

MainWindow::~MainWindow()
{
}

void MainWindow::reloadSessions()
{
    m_sessions = SessionStore::instance().all();
    m_tree->clear();
    QString q = m_filter->text().trimmed().toLower();
    QMap<QString, QTreeWidgetItem *> groups;

    // Show every known group (including empty ones created via group management).
    for (const QString &g : SessionStore::instance().groups()) {
        auto *gi = new QTreeWidgetItem(m_tree);
        gi->setText(0, g);
        gi->setData(0, Qt::UserRole, 0);
        gi->setExpanded(true);
        QFont f = gi->font(0); f.setBold(true); gi->setFont(0, f);
        groups.insert(g, gi);
    }

    for (const Session &s : m_sessions) {
        if (!q.isEmpty() && !s.name.toLower().contains(q) &&
            !s.host.toLower().contains(q) && !s.tags.toLower().contains(q))
            continue;
        QString g = s.group.isEmpty() ? "默认分组" : s.group;
        if (!groups.contains(g)) {
            auto *gi = new QTreeWidgetItem(m_tree);
            gi->setText(0, g);
            gi->setData(0, Qt::UserRole, 0);
            gi->setExpanded(true);
            QFont f = gi->font(0); f.setBold(true); gi->setFont(0, f);
            groups.insert(g, gi);
        }
        auto *it = new QTreeWidgetItem(groups.value(g));
        QColor c = s.protocol == Protocol::SSH ? QColor("#2d7ff9")
                 : (s.protocol == Protocol::VNC ? QColor("#18a86b") : QColor("#e06c28"));
        it->setIcon(0, makeIcon(protocolName(s.protocol).left(2), c));
        it->setText(0, QString("%1  (%2:%3)").arg(s.name, s.host).arg(s.port));
        it->setData(0, Qt::UserRole, s.id);
        it->setToolTip(0, QString("协议: %1\n主机: %2:%3\n用户: %4\n分组: %5\n标签: %6")
                       .arg(protocolName(s.protocol))
                       .arg(s.host).arg(s.port)
                       .arg(s.username, s.group, s.tags));
    }
    if (!q.isEmpty()) {
        for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
            QTreeWidgetItem *gi = m_tree->topLevelItem(i);
            if (gi->childCount() == 0) gi->setHidden(true);
        }
    }
}

QTreeWidgetItem *MainWindow::findItem(int id) const
{
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
        QTreeWidgetItem *g = m_tree->topLevelItem(i);
        for (int j = 0; j < g->childCount(); ++j)
            if (g->child(j)->data(0, Qt::UserRole).toInt() == id) return g->child(j);
    }
    return nullptr;
}

void MainWindow::onSessionDoubleClicked(QTreeWidgetItem *item, int)
{
    if (!item) return;
    int id = item->data(0, Qt::UserRole).toInt();
    if (id <= 0) return;
    Session s = SessionStore::instance().get(id);
    if (s.isValid()) openSession(s);
}

QWidget *MainWindow::createProtocolWidget(const Session &s)
{
    switch (s.protocol) {
    case Protocol::SSH: return new SshWidget(s);
    case Protocol::VNC: return new VncWidget(s);
    case Protocol::RDP: return new RdpWidget(s);
    }
    return new QWidget();
}

void MainWindow::openSession(const Session &s)
{
    SessionStore::instance().recordConnection(s);
    QString key = QString("%1:%2:%3").arg(s.id).arg(protocolName(s.protocol)).arg(s.host);
    if (m_openTabs.contains(s.id)) {
        QWidget *w = m_openTabs.value(s.id);
        int idx = m_tabs->indexOf(w);
        if (idx >= 0) { m_tabs->setCurrentIndex(idx); return; }
    }
    QWidget *w = createProtocolWidget(s);
    // All connection status lives in each desktop widget's own top status row
    // (same row as the 1:1 / fit / fullscreen buttons); no duplicate global bar.
    if (auto *vw = qobject_cast<VncWidget *>(w)) {
        connect(vw, &VncWidget::immersiveChanged, this, &MainWindow::setImmersive);
        connect(vw, &VncWidget::requestClose, this, [this, w]() {
            int idx = m_tabs->indexOf(w);
            if (idx >= 0) onTabClose(idx);
        });
    } else if (auto *rw = qobject_cast<RdpWidget *>(w)) {
        connect(rw, &RdpWidget::immersiveChanged, this, &MainWindow::setImmersive);
        connect(rw, &RdpWidget::requestClose, this, [this, w]() {
            int idx = m_tabs->indexOf(w);
            if (idx >= 0) onTabClose(idx);
        });
    }
    QColor c = s.protocol == Protocol::SSH ? QColor("#2d7ff9")
             : (s.protocol == Protocol::VNC ? QColor("#18a86b") : QColor("#e06c28"));
    int idx = m_tabs->addTab(w, makeIcon(protocolName(s.protocol).left(2), c), s.name);
    m_tabs->setCurrentIndex(idx);
    m_openTabs.insert(s.id, w);
    m_tabSessions.insert(w, s);
    Q_UNUSED(key);
}

void MainWindow::onTabClose(int index)
{
    QWidget *w = m_tabs->widget(index);
    // Silence any queued disconnect/error signals first so closing a tab
    // (middle-click, right-click "关闭连接", or the × button) never pops a
    // "重连/关闭" confirmation dialog on the way out.
    if (auto *vw = qobject_cast<VncWidget *>(w)) vw->beginClose();
    else if (auto *rw = qobject_cast<RdpWidget *>(w)) rw->beginClose();
    for (auto it = m_openTabs.begin(); it != m_openTabs.end(); ++it) {
        if (it.value() == w) { m_openTabs.erase(it); break; }
    }
    m_tabSessions.remove(w);
    m_tabs->removeTab(index);
    if (w) w->deleteLater();
}

bool MainWindow::eventFilter(QObject *obj, QEvent *ev)
{
    if (obj == m_tabs->tabBar() && ev->type() == QEvent::MouseButtonPress) {
        QMouseEvent *me = static_cast<QMouseEvent *>(ev);
        if (me->button() == Qt::MiddleButton) {
            int idx = m_tabs->tabBar()->tabAt(me->pos());
            if (idx >= 0 && idx < m_tabs->count()) {
                onTabClose(idx);
                return true;
            }
        }
    }
    return QMainWindow::eventFilter(obj, ev);
}

void MainWindow::onAddSession()
{
    Session s;
    s.group = "默认分组";
    s.port = 22;
    SessionEditor ed(s, this);
    if (ed.exec() == QDialog::Accepted) {
        Session ns = ed.session();
        if (!ns.isValid()) {
            QMessageBox::warning(this, "无效会话", "请填写名称和主机地址");
            return;
        }
        SessionStore::instance().add(ns);
        reloadSessions();
    }
}

void MainWindow::onEditSession()
{
    QTreeWidgetItem *it = m_tree->currentItem();
    if (!it) return;
    int id = it->data(0, Qt::UserRole).toInt();
    if (id <= 0) return;
    Session s = SessionStore::instance().get(id);
    SessionEditor ed(s, this);
    if (ed.exec() == QDialog::Accepted) {
        Session ns = ed.session();
        if (!ns.isValid()) {
            QMessageBox::warning(this, "无效会话", "请填写名称和主机地址");
            return;
        }
        ns.id = id;
        SessionStore::instance().update(ns);
        reloadSessions();
    }
}

void MainWindow::onDeleteSession()
{
    QTreeWidgetItem *it = m_tree->currentItem();
    if (!it) return;
    int id = it->data(0, Qt::UserRole).toInt();
    if (id <= 0) return;
    Session s = SessionStore::instance().get(id);
    QMessageBox mb(this);
    mb.setIcon(QMessageBox::Question);
    mb.setWindowTitle("删除会话");
    mb.setText("确定删除会话「" + s.name + "」？");
    QPushButton *bYes = mb.addButton("是(&Y)", QMessageBox::YesRole);
    mb.addButton("否(&N)", QMessageBox::NoRole);
    mb.setDefaultButton(bYes);
    mb.exec();
    if (mb.clickedButton() != bYes) return;
    SessionStore::instance().remove(id);
    reloadSessions();
}

void MainWindow::onImport1Remote()
{
    QString path = QFileDialog::getOpenFileName(this, "导入 1Remote 数据",
        QDir::homePath(), "1Remote JSON (*.json);;所有文件 (*)");
    if (path.isEmpty()) return;

    QList<Session> incoming;
    QString err;
    if (!DataIO::import1Remote(path, &incoming, &err)) {
        QMessageBox::warning(this, "导入失败", err.isEmpty() ? "无法解析 1Remote 数据文件" : err);
        return;
    }
    if (incoming.isEmpty()) {
        QMessageBox::information(this, "导入 1Remote 数据", "文件中没有可导入的 RDP / VNC / SSH 连接。");
        return;
    }

    const QList<Session> existing = SessionStore::instance().all();
    QSet<QString> ids;
    for (const Session &s : existing) ids.insert(DataIO::identityOf(s));
    int dup = 0;
    for (const Session &s : incoming)
        if (ids.contains(DataIO::identityOf(s))) ++dup;

    QMessageBox mb(this);
    mb.setWindowTitle("导入 1Remote 数据");
    mb.setText(QString("解析到 %1 条连接，其中 %2 条与现有会话重复。\n请选择处理方式：")
               .arg(incoming.size()).arg(dup));
    mb.addButton("跳过重复并导入", QMessageBox::AcceptRole);
    QPushButton *bOverwrite = mb.addButton("覆盖重复并导入", QMessageBox::ActionRole);
    QPushButton *bCancel = mb.addButton("取消", QMessageBox::RejectRole);
    mb.exec();
    if (mb.clickedButton() == bCancel) return;
    const bool overwrite = (mb.clickedButton() == bOverwrite);

    QMap<QString, int> existingId;
    for (const Session &s : existing) existingId.insert(DataIO::identityOf(s), s.id);

    int added = 0, updated = 0, skipped = 0;
    for (Session s : incoming) {
        QString k = DataIO::identityOf(s);
        if (existingId.contains(k)) {
            if (overwrite) {
                s.id = existingId.value(k);
                if (SessionStore::instance().update(s)) ++updated;
            } else {
                ++skipped;
            }
        } else {
            if (SessionStore::instance().add(s)) ++added;
        }
    }
    reloadSessions();
    QMessageBox::information(this, "导入完成",
        QString("成功导入 %1 条，覆盖更新 %2 条，跳过 %3 条。")
        .arg(added).arg(updated).arg(skipped));
}

void MainWindow::onExport1Remote()
{
    if (!verifyCurrentUserPassword(this, "导出数据")) return;
    if (m_sessions.isEmpty()) {
        QMessageBox::information(this, "导出", "当前没有可导出的会话。");
        return;
    }
    DataExportDialog dlg(m_sessions, this);
    if (dlg.exec() != QDialog::Accepted) return;
    QList<Session> chosen = dlg.selectedSessions();
    if (chosen.isEmpty()) {
        QMessageBox::information(this, "导出", "请至少勾选一条会话。");
        return;
    }
    QString path = QFileDialog::getSaveFileName(this, "导出为 1Remote JSON",
        QDir::homePath() + "/1Remote-connections.json", "1Remote JSON (*.json)");
    if (path.isEmpty()) return;
    QString err;
    if (!DataIO::export1Remote(chosen, path, &err)) {
        QMessageBox::warning(this, "导出失败", err);
        return;
    }
    QMessageBox::information(this, "导出完成",
        QString("已导出 %1 条连接到：\n%2\n\n提示：1Remote JSON 含明文密码，请妥善保管该文件。")
        .arg(chosen.size()).arg(path));
}

void MainWindow::onBackupData()
{
    if (!verifyCurrentUserPassword(this, "备份数据")) return;
    QString path = QFileDialog::getSaveFileName(this, "备份全部数据",
        QDir::homePath() + "/" + DataIO::defaultBackupFileName(), "RemoteDeskHub 备份 (*.json)");
    if (path.isEmpty()) return;
    QString err;
    if (!DataIO::exportBackup(SessionStore::instance().all(), path, &err)) {
        QMessageBox::warning(this, "备份失败", err);
        return;
    }
    QMessageBox::information(this, "备份完成",
        QString("已备份 %1 条会话到：\n%2\n\n提示：备份文件含明文密码，请妥善保管。")
        .arg(SessionStore::instance().all().size()).arg(path));
}

void MainWindow::onRestoreData()
{
    QString path = QFileDialog::getOpenFileName(this, "恢复数据备份",
        QDir::homePath(), "RemoteDeskHub 备份 / JSON (*.json)");
    if (path.isEmpty()) return;

    QList<Session> incoming;
    QString err;
    if (!DataIO::importBackup(path, &incoming, &err)) {
        QMessageBox::warning(this, "恢复失败", err.isEmpty() ? "无法解析备份文件" : err);
        return;
    }
    if (incoming.isEmpty()) {
        QMessageBox::information(this, "恢复数据备份", "备份文件中没有会话数据。");
        return;
    }

    QMessageBox mb(this);
    mb.setWindowTitle("恢复数据备份");
    mb.setText(QString("备份文件包含 %1 条会话。\n请选择恢复方式（恢复前会自动备份当前数据）：")
               .arg(incoming.size()));
    QPushButton *bReplace = mb.addButton("覆盖现有数据", QMessageBox::DestructiveRole);
    mb.addButton("合并（跳过重复）", QMessageBox::AcceptRole);
    QPushButton *bCancel = mb.addButton("取消", QMessageBox::RejectRole);
    mb.exec();
    if (mb.clickedButton() == bCancel) return;
    const bool replace = (mb.clickedButton() == bReplace);

    // Safety snapshot before changing the database
    QString backupDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/auto-backups";
    QDir().mkpath(backupDir);
    DataIO::exportBackup(SessionStore::instance().all(),
                         backupDir + "/before-restore-" +
                         QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss") + ".json");

    int added = 0, skipped = 0;
    if (replace) {
        for (const Session &s : SessionStore::instance().all())
            SessionStore::instance().remove(s.id);
        for (Session s : incoming)
            if (SessionStore::instance().add(s)) ++added;
    } else {
        QSet<QString> ids;
        for (const Session &s : SessionStore::instance().all()) ids.insert(DataIO::identityOf(s));
        for (Session s : incoming) {
            QString k = DataIO::identityOf(s);
            if (ids.contains(k)) { ++skipped; continue; }
            if (SessionStore::instance().add(s)) { ++added; ids.insert(k); }
        }
    }
    reloadSessions();
    QMessageBox::information(this, "恢复完成",
        QString("已恢复 %1 条会话，跳过 %2 条。\n当前数据快照已自动保存在应用数据目录的 auto-backups 中。")
        .arg(added).arg(skipped));
}

void MainWindow::rebuildHistoryMenu()
{
    if (!m_historyMenu) return;
    m_historyMenu->clear();
    const QList<ConnectionHistory> hist = SessionStore::instance().history(10);
    if (hist.isEmpty()) {
        QAction *a = m_historyMenu->addAction("暂无历史连接");
        a->setEnabled(false);
        return;
    }
    for (const ConnectionHistory &h : hist) {
        QString label = QString("[%1] %2  —  %3:%4")
                        .arg(h.protocol, h.name, h.host).arg(h.port);
        QAction *a = m_historyMenu->addAction(label);
        a->setToolTip(h.connectedAt.isValid()
                      ? h.connectedAt.toString("yyyy-MM-dd HH:mm:ss") : QString());
        connect(a, &QAction::triggered, this, [this, h](){
            Session s = SessionStore::instance().get(h.sessionId);
            if (s.isValid()) { openSession(s); return; }
            // Session was deleted since: reconnect from the history snapshot
            Session t;
            t.name = h.name;
            t.protocol = protocolFromName(h.protocol);
            t.host = h.host;
            t.port = h.port > 0 ? h.port : t.defaultPort();
            t.username = h.username;
            t.password = h.password;
            t.group = "默认分组";
            openSession(t);
        });
    }
    m_historyMenu->addSeparator();
    m_historyMenu->addAction("清空历史连接", this, [](){ SessionStore::instance().clearHistory(); });
}

QString MainWindow::uniqueSessionName(const QString &base) const
{
    QString b = base.trimmed();
    if (b.isEmpty()) b = "未命名";
    QSet<QString> names;
    for (const Session &s : SessionStore::instance().all()) names.insert(s.name);
    if (!names.contains(b)) return b;
    for (int i = 2; ; ++i) {
        QString cand = QString("%1-%2").arg(b).arg(i);
        if (!names.contains(cand)) return cand;
    }
}

QString MainWindow::promptGroupName(const QString &title, const QString &defaultValue)
{
    bool ok = false;
    QString name = QInputDialog::getText(this, title, "分组名称：",
                                         QLineEdit::Normal, defaultValue, &ok).trimmed();
    if (!ok || name.isEmpty()) return QString();
    if (name == "默认分组") {
        QMessageBox::information(this, title, "「默认分组」已存在，请使用其他名称。");
        return QString();
    }
    if (!SessionStore::instance().addGroup(name)) {
        QMessageBox::warning(this, title, "无法创建分组。");
        return QString();
    }
    return name;
}

void MainWindow::onQuickConnect()
{
    Session s;
    s.group = "默认分组";
    s.port = 22;
    SessionEditor ed(s, this, true);
    if (ed.exec() != QDialog::Accepted) return;
    Session cs = ed.session();
    if (cs.host.trimmed().isEmpty()) {
        QMessageBox::warning(this, "快速连接", "请填写主机地址");
        return;
    }
    if (cs.name.trimmed().isEmpty()) cs.name = cs.host.trimmed();
    cs.group = "默认分组";
    if (ed.action() == SessionEditor::Action::SaveAndConnect) {
        cs.name = uniqueSessionName(cs.host.trimmed());
        if (SessionStore::instance().add(cs)) reloadSessions();
    }
    openSession(cs);
}

void MainWindow::onTreeContextMenu(const QPoint &pos)
{
    QTreeWidgetItem *it = m_tree->itemAt(pos);
    QMenu menu(this);
    if (!it) {
        // Blank area: create a new group
        menu.addAction("新建分组", this, [this](){
            QString name = promptGroupName("新建分组");
            if (!name.isEmpty()) reloadSessions();
        });
        menu.exec(m_tree->viewport()->mapToGlobal(pos));
        return;
    }
    int id = it->data(0, Qt::UserRole).toInt();
    if (id <= 0) {
        // Group node
        QString g = it->text(0);
        menu.addAction("新建分组", this, [this](){
            QString name = promptGroupName("新建分组");
            if (!name.isEmpty()) reloadSessions();
        });
        if (g != "默认分组") {
            menu.addSeparator();
            menu.addAction("重命名分组", this, [this, g](){
                bool ok = false;
                QString ng = QInputDialog::getText(this, "重命名分组", "新分组名称：",
                                                   QLineEdit::Normal, g, &ok).trimmed();
                if (!ok || ng.isEmpty() || ng == g) return;
                if (ng == "默认分组") {
                    QMessageBox::information(this, "重命名分组", "不能重命名为「默认分组」。");
                    return;
                }
                for (Session s : SessionStore::instance().all()) {
                    if (s.group == g) { s.group = ng; SessionStore::instance().update(s); }
                }
                SessionStore::instance().removeGroup(g);
                SessionStore::instance().addGroup(ng);
                reloadSessions();
            });
            menu.addAction("删除分组", this, [this, g](){
                int count = 0;
                for (const Session &s : SessionStore::instance().all())
                    if (s.group == g) ++count;
                QMessageBox mb(this);
                mb.setIcon(QMessageBox::Question);
                mb.setWindowTitle("删除分组");
                mb.setText(QString("确定删除分组「%1」？").arg(g));
                mb.setInformativeText(count > 0
                    ? QString("该分组下的 %1 条会话将移入「默认分组」，会话本身不会被删除。").arg(count)
                    : "该分组为空。");
                QPushButton *bYes = mb.addButton("是(&Y)", QMessageBox::YesRole);
                mb.addButton("否(&N)", QMessageBox::NoRole);
                mb.setDefaultButton(bYes);
                mb.exec();
                if (mb.clickedButton() != bYes) return;
                for (Session s : SessionStore::instance().all()) {
                    if (s.group == g) { s.group = "默认分组"; SessionStore::instance().update(s); }
                }
                SessionStore::instance().removeGroup(g);
                reloadSessions();
            });
        }
        menu.exec(m_tree->viewport()->mapToGlobal(pos));
        return;
    }

    // Session node
    Session s = SessionStore::instance().get(id);
    menu.addAction("连接", this, [this, s](){
        if (s.isValid()) openSession(s);
    });
    menu.addAction("编辑", this, &MainWindow::onEditSession);
    QMenu *groupMenu = menu.addMenu("归组到");
    const QStringList groups = SessionStore::instance().groups();
    for (const QString &g : groups) {
        groupMenu->addAction(g, this, [this, s, g](){
            Session ns = s;
            ns.group = g;
            SessionStore::instance().update(ns);
            reloadSessions();
        });
    }
    groupMenu->addSeparator();
    groupMenu->addAction("新建分组...", this, [this, s](){
        QString name = promptGroupName("新建分组");
        if (name.isEmpty()) return;
        Session ns = s;
        ns.group = name;
        SessionStore::instance().update(ns);
        reloadSessions();
    });
    menu.addSeparator();
    menu.addAction("删除", this, &MainWindow::onDeleteSession);
    menu.exec(m_tree->viewport()->mapToGlobal(pos));
}

void MainWindow::onTabContextMenu(const QPoint &pos)
{
    QTabBar *bar = m_tabs ? m_tabs->tabBar() : nullptr;
    if (!bar) return;
    int index = bar->tabAt(pos);
    if (index < 0 || index >= m_tabs->count()) return;
    QWidget *w = m_tabs->widget(index);
    if (!w || !m_tabSessions.contains(w)) return;
    Session s = m_tabSessions.value(w);

    QMenu menu(this);
    menu.addAction("重新连接", this, [this, s, index](){
        onTabClose(index);
        openSession(s);
    });
    menu.addAction("保存连接", this, [this, s, w](){
        Session ns = s;
        ns.id = 0;
        ns.name = uniqueSessionName(s.host.trimmed().isEmpty() ? s.name.trimmed() : s.host.trimmed());
        ns.group = "默认分组";
        if (SessionStore::instance().add(ns)) {
            reloadSessions();
            m_tabSessions.insert(w, ns);
        }
    });
    menu.addSeparator();
    menu.addAction("关闭连接", this, [this, index](){
        onTabClose(index);
    });
    menu.exec(bar->mapToGlobal(pos));
}

void MainWindow::onTrayActivated(QSystemTrayIcon::ActivationReason reason)
{
    if (reason == QSystemTrayIcon::DoubleClick || reason == QSystemTrayIcon::Trigger) {
        if (isVisible() && !isMinimized()) hide();
        else { show(); raise(); activateWindow(); }
    }
}

void MainWindow::closeEvent(QCloseEvent *e)
{
    // Only ask when there are active session tabs; with no connections, quit directly.
    if (m_tabs && m_tabs->count() > 0) {
        QMessageBox mb(this);
        mb.setIcon(QMessageBox::Question);
        mb.setWindowTitle("退出 RemoteDeskHub");
        mb.setText("确定要关闭并退出 RemoteDeskHub 吗？");
        mb.setInformativeText("当前还有 " + QString::number(m_tabs->count())
                              + " 个已打开的远程连接会话，退出后将被断开。");
        QPushButton *bYes = mb.addButton("是(&Y)", QMessageBox::YesRole);
        QPushButton *bNo = mb.addButton("否(&N)", QMessageBox::NoRole);
        mb.setDefaultButton(bNo);
        mb.exec();
        if (mb.clickedButton() != bYes) {
            e->ignore();
            return;
        }
    }
    if (m_tray) m_tray->hide();
    e->accept();
}

void MainWindow::changeEvent(QEvent *e)
{
    QMainWindow::changeEvent(e);
    if (e->type() == QEvent::WindowStateChange && m_titleBar)
        m_titleBar->syncMaxButton();
}

void MainWindow::keyPressEvent(QKeyEvent *e)
{
    if (e->key() == Qt::Key_Escape && isFullScreen()) {
        showNormal();
        restoreChrome();
        e->accept();
        return;
    }
    QMainWindow::keyPressEvent(e);
}

void MainWindow::setImmersive(bool on)
{
    if (on) {
        if (m_leftPanel) m_leftPanel->hide();
        if (m_titleBar) m_titleBar->hide();
        if (m_tabs && m_tabs->tabBar()) m_tabs->tabBar()->hide();
        // QTabWidget::pane normally has a 1px light border and white background.
        // In true fullscreen (with tabBar hidden) that border shows up as a
        // 1px light/white line along the left, right and bottom edges.
        if (m_tabs) {
            m_tabs->setProperty("immersive", true);
            m_tabs->setStyleSheet(
                "QTabWidget, QTabWidget::pane { border: none; background: #0b0d12; top: 0px; }");
            m_tabs->style()->unpolish(m_tabs);
            m_tabs->style()->polish(m_tabs);
        }
    } else {
        restoreChrome();
    }
}

void MainWindow::restoreChrome()
{
    if (m_leftPanel) m_leftPanel->show();
    if (m_titleBar) m_titleBar->show();
    if (m_tabs && m_tabs->tabBar()) m_tabs->tabBar()->show();
    if (m_tabs) {
        m_tabs->setProperty("immersive", false);
        m_tabs->setStyleSheet(QString());
        m_tabs->style()->unpolish(m_tabs);
        m_tabs->style()->polish(m_tabs);
    }
}
