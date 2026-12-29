#include "sessioneditor.h"

#include <QVBoxLayout>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QLineEdit>
#include <QComboBox>
#include <QSpinBox>
#include <QCheckBox>
#include <QPlainTextEdit>
#include <QStackedWidget>
#include <QPushButton>
#include <QLabel>
#include <QGroupBox>
#include <QFileDialog>
#include <QPainter>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QFontMetrics>
#include <QStyle>
#include <QStyleOptionFrame>
#include <QTimer>

// Password field: use QLineEdit's native Password echo mode so cursor placement,
// drag-selection / selection highlight, Home/End and text scrolling all behave
// exactly like a normal line edit. Only the single just-typed character is
// briefly revealed in plain text (~0.9s) by overdrawing its mask dot.
class PasswordLineEdit : public QLineEdit
{
public:
    explicit PasswordLineEdit(const QString &text = QString(), QWidget *parent = nullptr)
        : QLineEdit(text, parent)
    {
        setEchoMode(QLineEdit::Password);
        setStyleSheet("color:#1f242d;");
        m_timer.setSingleShot(true);
        m_timer.setInterval(900);
        connect(&m_timer, &QTimer::timeout, this, [this](){ update(); });
    }

protected:
    void keyPressEvent(QKeyEvent *e) override
    {
        const int beforeSize = text().size();
        const int selStart = selectionStart();
        const int selLen = selectedText().size();
        QLineEdit::keyPressEvent(e);
        // Only reveal when a single printable character was inserted (not paste/backspace).
        const ushort ch = e->text().size() == 1 ? e->text().at(0).unicode() : 0;
        if (ch >= 32 && ch != 127 &&
            text().size() == beforeSize - selLen + 1) {
            m_revealPos = selStart >= 0 ? selStart : qMax(0, cursorPosition() - 1);
            m_timer.start();
        }
        update();
    }

    void mousePressEvent(QMouseEvent *e) override
    {
        m_timer.stop(); // never leave a revealed character while selecting
        QLineEdit::mousePressEvent(e);
        update();
    }

    void paintEvent(QPaintEvent *e) override
    {
        QLineEdit::paintEvent(e); // native dots, selection highlight and cursor
        const QString t = text();
        if (!m_timer.isActive() || m_revealPos < 0 || m_revealPos >= t.size()) return;

        QStyleOptionFrame opt;
        initStyleOption(&opt);
        const QRect cr = style()->subElementRect(QStyle::SE_LineEditContents, &opt, this);
        const QFontMetrics fm(font());
        const int dotW = qMax(8, fm.width(QChar(0x25cf))); // Qt's Password echo char
        const int firstVisible = qMax(0, cursorPositionAt(QPoint(cr.left() + 2, cr.center().y())));
        const int x = cr.left() + (m_revealPos - firstVisible) * dotW;
        if (x < cr.left() || x + dotW > cr.right()) return;

        QPainter p(this);
        p.setClipRect(cr);
        p.fillRect(QRect(x, cr.top(), dotW, cr.height()), palette().color(QPalette::Base));
        p.setPen(palette().color(QPalette::Text));
        p.drawText(QRect(x, cr.top(), dotW, cr.height()), Qt::AlignCenter, QString(t.at(m_revealPos)));
    }

private:
    QTimer m_timer;
    int m_revealPos = -1;
};

SessionEditor::SessionEditor(const Session &session, QWidget *parent, bool quickConnect)
    : QDialog(parent), m_orig(session)
{
    setWindowTitle(quickConnect ? "快速连接" : (session.id ? "编辑会话" : "新建会话"));
    resize(520, quickConnect ? 480 : 560);

    auto *root = new QVBoxLayout(this);
    auto *form = new QFormLayout();
    form->setLabelAlignment(Qt::AlignRight);
    form->setHorizontalSpacing(16);
    form->setVerticalSpacing(9);

    m_name = new QLineEdit(session.name);
    m_protocol = new QComboBox();
    m_protocol->addItem("SSH", (int)Protocol::SSH);
    m_protocol->addItem("VNC", (int)Protocol::VNC);
    m_protocol->addItem("RDP", (int)Protocol::RDP);
    m_protocol->setCurrentIndex((int)session.protocol);
    m_host = new QLineEdit(session.host);
    m_port = new QSpinBox();
    m_port->setRange(1, 65535);
    m_port->setValue(session.port ? session.port : session.defaultPort());
    m_user = new QLineEdit(session.username);
    m_password = new PasswordLineEdit(session.password);
    m_group = new QLineEdit(session.group);
    m_tags = new QLineEdit(session.tags);

    form->addRow("名称 *", m_name);
    form->addRow("协议", m_protocol);
    auto *hl = new QHBoxLayout();
    hl->addWidget(m_host, 1);
    hl->addWidget(new QLabel("端口"), 0);
    hl->addWidget(m_port);
    form->addRow("主机 / 端口 *", hl);
    form->addRow("用户名", m_user);
    form->addRow("密码", m_password);
    form->addRow("分组", m_group);
    form->addRow("标签", m_tags);
    if (quickConnect) {
        // Quick connect omits name / group / tag fields entirely.
        auto hideRow = [form](QWidget *field) {
            if (QWidget *lbl = form->labelForField(field)) lbl->hide();
            field->hide();
        };
        hideRow(m_name);
        hideRow(m_group);
        hideRow(m_tags);
    }
    root->addLayout(form);

    // Protocol-specific options
    m_protoStack = new QStackedWidget();

    // SSH options
    m_sshOpts = new QWidget();
    auto *sshForm = new QFormLayout(m_sshOpts);
    m_keyFile = new QLineEdit(session.keyFile);
    auto *keyBtn = new QPushButton("...");
    keyBtn->setFixedWidth(30);
    auto *keyHl = new QHBoxLayout();
    keyHl->addWidget(m_keyFile, 1); keyHl->addWidget(keyBtn);
    connect(keyBtn, &QPushButton::clicked, this, [this](){
        QString f = QFileDialog::getOpenFileName(this, "选择私钥");
        if (!f.isEmpty()) m_keyFile->setText(f);
    });
    sshForm->addRow("私钥文件", keyHl);
    sshForm->addRow(new QLabel("提示：留空密码时使用密钥/无密码认证"));
    m_protoStack->addWidget(m_sshOpts);

    // VNC options
    m_vncOpts = new QWidget();
    auto *vncForm = new QFormLayout(m_vncOpts);
    vncForm->setHorizontalSpacing(16);
    vncForm->setVerticalSpacing(9);
    m_sshTunnel = new QCheckBox("通过 SSH 隧道加密连接 (推荐)");
    m_sshTunnel->setChecked(session.sshTunnel);
    m_tunnelPort = new QSpinBox();
    m_tunnelPort->setRange(1, 65535);
    m_tunnelPort->setValue(session.sshTunnelPort ? session.sshTunnelPort : 22);
    vncForm->addRow(m_sshTunnel);
    vncForm->addRow("SSH 隧道端口", m_tunnelPort);
    m_vncTunnelHint = new QLabel("SSH 登录用上方「用户名/密码」，加密转发至远端 127.0.0.1:<端口>");
    m_vncTunnelHint->setWordWrap(true);
    vncForm->addRow(m_vncTunnelHint);
    m_vncPasswordLabel = new QLabel("VNC 密码");
    m_vncPassword = new PasswordLineEdit(session.vncPassword);
    m_vncPassword->setPlaceholderText("留空则用上方密码");
    vncForm->addRow(m_vncPasswordLabel, m_vncPassword);

    m_vncEncoding = new QComboBox();
    const QStringList encNames = {
        "自动（推荐）", "Tight（高压缩）", "Ultra（UltraVNC）",
        "ZRLE（均衡）", "Zlib", "Hextile", "Raw（不压缩）"
    };
    for (int i = 0; i < encNames.size(); ++i)
        m_vncEncoding->addItem(encNames.at(i), i);
    m_vncEncoding->setCurrentIndex(qBound(0, session.vncEncoding, encNames.size() - 1));

    m_vncCompressLevel = new QComboBox();
    m_vncCompressLevel->addItem("默认", -1);
    for (int l = 0; l <= 9; ++l)
        m_vncCompressLevel->addItem(QString::number(l) +
            (l == 0 ? "（最快）" : (l == 9 ? "（最高压缩）" : "")), l);
    int ci = m_vncCompressLevel->findData(qBound(-1, session.vncCompressLevel, 9));
    m_vncCompressLevel->setCurrentIndex(ci >= 0 ? ci : 0);

    m_vncQualityLevel = new QComboBox();
    m_vncQualityLevel->addItem("默认", -1);
    for (int l = 0; l <= 9; ++l)
        m_vncQualityLevel->addItem(QString::number(l) +
            (l == 0 ? "（最省流量）" : (l == 9 ? "（最高画质）" : "")), l);
    int qi = m_vncQualityLevel->findData(qBound(-1, session.vncQualityLevel, 9));
    m_vncQualityLevel->setCurrentIndex(qi >= 0 ? qi : 0);

    m_vncCursorMode = new QComboBox();
    m_vncCursorMode->addItem("本地光标（默认，隐藏服务器绘制）", 1);
    m_vncCursorMode->addItem("服务器光标（隐藏本地）", 0);
    m_vncCursorMode->addItem("同时显示两者", 2);
    int cmi = m_vncCursorMode->findData(qBound(0, session.vncCursorMode, 2));
    m_vncCursorMode->setCurrentIndex(cmi >= 0 ? cmi : 0);

    vncForm->addRow("编码方式", m_vncEncoding);
    vncForm->addRow("压缩等级", m_vncCompressLevel);
    vncForm->addRow("图像质量", m_vncQualityLevel);
    vncForm->addRow("鼠标指针", m_vncCursorMode);
    m_protoStack->addWidget(m_vncOpts);

    // RDP options
    m_rdpOpts = new QWidget();
    auto *rdpForm = new QFormLayout(m_rdpOpts);
    rdpForm->setHorizontalSpacing(16);
    rdpForm->setVerticalSpacing(9);
    m_domain = new QLineEdit(session.domain);

    m_resPreset = new QComboBox();
    m_resPreset->addItem("自定义", QSize());
    const QSize commonRes[] = {
        QSize(800, 600),   QSize(1024, 768),  QSize(1280, 720),
        QSize(1280, 800),  QSize(1366, 768),  QSize(1440, 900),
        QSize(1600, 900),  QSize(1600, 1200), QSize(1680, 1050),
        QSize(1920, 1080), QSize(1920, 1200), QSize(2048, 1152),
        QSize(2560, 1440), QSize(2560, 1600), QSize(3840, 2160),
        QSize(3840, 2560)
    };
    for (const QSize &szVal : commonRes)
        m_resPreset->addItem(QString("%1 x %2").arg(szVal.width()).arg(szVal.height()), szVal);

    m_width = new QSpinBox(); m_width->setRange(640, 4096); m_width->setSingleStep(64);
    m_width->setValue(session.width);
    m_height = new QSpinBox(); m_height->setRange(480, 2560); m_height->setSingleStep(64);
    m_height->setValue(session.height);
    // Select matching preset if the saved size is one of them
    int matchIdx = 0;
    for (int i = 1; i < m_resPreset->count(); ++i) {
        QSize v = m_resPreset->itemData(i).toSize();
        if (v.width() == session.width && v.height() == session.height) { matchIdx = i; break; }
    }
    m_resPreset->setCurrentIndex(matchIdx);

    m_depth = new QComboBox();
    m_depth->addItem("32 bit", 32); m_depth->addItem("24 bit", 24); m_depth->addItem("16 bit", 16);
    m_depth->setCurrentIndex(qMax(0, m_depth->findData(session.colorDepth)));

    m_desktopScale = new QComboBox();
    const int scales[] = {100, 125, 150, 200, 250, 300};
    for (int sc : scales) {
        m_desktopScale->addItem(QString("%1%").arg(sc), sc);
    }
    m_desktopScale->setToolTip("设置远程 Windows 会话的显示缩放比例，服务端跟随客户端所选的缩放。");
    m_desktopScale->setCurrentIndex(qMax(0, m_desktopScale->findData(session.rdpDesktopScale)));

    m_rdpAdaptWindow = new QCheckBox("自适应窗口大小（桌面分辨率随窗口变化）");
    m_rdpAdaptWindow->setChecked(session.rdpAdaptWindow);
    m_rdpAutoFullScreen = new QCheckBox("连接后自动全屏");
    m_rdpAutoFullScreen->setChecked(session.rdpAutoFullScreen);

    auto *sz = new QHBoxLayout();
    sz->setSpacing(6);
    m_resXLabel = new QLabel("x");
    sz->addWidget(m_width); sz->addWidget(m_resXLabel); sz->addWidget(m_height);
    m_resPresetLabel = new QLabel("常用分辨率");
    m_customResLabel = new QLabel("自定义分辨率");
    rdpForm->addRow("域 (可选)", m_domain);
    rdpForm->addRow(m_resPresetLabel, m_resPreset);
    rdpForm->addRow(m_customResLabel, sz);
    rdpForm->addRow("远程桌面缩放", m_desktopScale);
    rdpForm->addRow("色深", m_depth);
    rdpForm->addRow(m_rdpAdaptWindow);
    rdpForm->addRow(m_rdpAutoFullScreen);
    m_protoStack->addWidget(m_rdpOpts);

    auto *grp = new QGroupBox("协议选项");
    auto *gl = new QVBoxLayout(grp);
    gl->addWidget(m_protoStack);
    root->addWidget(grp);

    m_notes = new QPlainTextEdit(session.notes);
    m_notes->setMaximumHeight(90);
    root->addWidget(new QLabel("备注"));
    root->addWidget(m_notes);

    auto *btns = new QHBoxLayout();
    btns->addStretch();
    auto *ok = new QPushButton(quickConnect ? "连接(&C)" : "保存");
    QPushButton *saveAndConnect = nullptr;
    if (quickConnect) {
        saveAndConnect = new QPushButton("保存并连接");
        btns->addWidget(ok);
        btns->addWidget(saveAndConnect);
    } else {
        btns->addWidget(ok);
    }
    auto *cancel = new QPushButton("取消");
    btns->addWidget(cancel);
    root->addLayout(btns);

    connect(m_protocol, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &SessionEditor::onProtocolChanged);
    connect(m_resPreset, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &SessionEditor::onResolutionPresetChanged);
    connect(m_width, QOverload<int>::of(&QSpinBox::valueChanged),
            this, &SessionEditor::onCustomResolutionChanged);
    connect(m_height, QOverload<int>::of(&QSpinBox::valueChanged),
            this, &SessionEditor::onCustomResolutionChanged);
    connect(m_rdpAdaptWindow, &QCheckBox::toggled,
            this, &SessionEditor::onAdaptWindowChanged);
    onAdaptWindowChanged(m_rdpAdaptWindow->isChecked());
    connect(m_sshTunnel, &QCheckBox::toggled, this, &SessionEditor::onVncTunnelChanged);
    onVncTunnelChanged(m_sshTunnel->isChecked());
    connect(ok, &QPushButton::clicked, this, [this, quickConnect](){
        m_action = quickConnect ? Action::Connect : Action::Save;
        accept();
    });
    if (saveAndConnect)
        connect(saveAndConnect, &QPushButton::clicked, this, [this](){
            m_action = Action::SaveAndConnect;
            accept();
        });
    connect(cancel, &QPushButton::clicked, this, [this](){
        m_action = Action::Cancel;
        reject();
    });
    onProtocolChanged(m_protocol->currentIndex());
}

void SessionEditor::onProtocolChanged(int idx)
{
    Protocol p = (Protocol)m_protocol->itemData(idx).toInt();
    m_protoStack->setCurrentIndex(idx);
    if (m_port->value() == m_orig.defaultPort() || m_port->text().isEmpty())
        m_port->setValue(p == Protocol::SSH ? 22 : (p == Protocol::VNC ? 5900 : 3389));
    m_orig.protocol = p;
}

void SessionEditor::onResolutionPresetChanged(int idx)
{
    QSize sz = m_resPreset->itemData(idx).toSize();
    if (!sz.isValid()) return;
    m_width->blockSignals(true);
    m_height->blockSignals(true);
    m_width->setValue(sz.width());
    m_height->setValue(sz.height());
    m_width->blockSignals(false);
    m_height->blockSignals(false);
}

void SessionEditor::onCustomResolutionChanged()
{
    QSize cur(m_width->value(), m_height->value());
    for (int i = 1; i < m_resPreset->count(); ++i) {
        if (m_resPreset->itemData(i).toSize() == cur) {
            if (m_resPreset->currentIndex() != i)
                m_resPreset->setCurrentIndex(i);
            return;
        }
    }
    if (m_resPreset->currentIndex() != 0)
        m_resPreset->setCurrentIndex(0);
}

void SessionEditor::onAdaptWindowChanged(bool on)
{
    m_resPreset->setDisabled(on);
    m_width->setDisabled(on);
    m_height->setDisabled(on);
    if (m_resPresetLabel) m_resPresetLabel->setDisabled(on);
    if (m_customResLabel) m_customResLabel->setDisabled(on);
    if (m_resXLabel) m_resXLabel->setDisabled(on);
}

void SessionEditor::onVncTunnelChanged(bool on)
{
    m_tunnelPort->setEnabled(on);
    m_vncTunnelHint->setVisible(on);
    m_vncPasswordLabel->setVisible(on);
    m_vncPassword->setVisible(on);
}

Session SessionEditor::session() const
{
    Session s = m_orig;
    s.name = m_name->text().trimmed();
    s.protocol = (Protocol)m_protocol->currentData().toInt();
    s.host = m_host->text().trimmed();
    s.port = m_port->value();
    s.username = m_user->text().trimmed();
    s.password = m_password->text();
    s.group = m_group->text().trimmed();
    if (s.group.isEmpty()) s.group = "默认分组";
    s.tags = m_tags->text().trimmed();
    s.notes = m_notes->toPlainText();
    s.width = m_width->value();
    s.height = m_height->value();
    s.colorDepth = m_depth->currentData().toInt();
    s.domain = m_domain->text().trimmed();
    s.rdpAdaptWindow = m_rdpAdaptWindow->isChecked();
    s.rdpAutoFullScreen = m_rdpAutoFullScreen->isChecked();
    s.rdpDesktopScale = m_desktopScale->currentData().toInt();
    s.keyFile = m_keyFile->text().trimmed();
    s.sshTunnel = m_sshTunnel->isChecked();
    s.sshTunnelPort = m_tunnelPort->value();
    s.vncPassword = m_vncPassword->text();
    s.vncEncoding = m_vncEncoding->currentData().toInt();
    s.vncCompressLevel = m_vncCompressLevel->currentData().toInt();
    s.vncQualityLevel = m_vncQualityLevel->currentData().toInt();
    s.vncCursorMode = m_vncCursorMode->currentData().toInt();
    return s;
}
