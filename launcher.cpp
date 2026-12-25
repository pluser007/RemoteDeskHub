#include "launcher.h"

#include <QVBoxLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QListWidgetItem>
#include <QKeyEvent>
#include <QShowEvent>
#include <QApplication>
#include <QScreen>

Launcher::Launcher(const QList<Session> &sessions, QWidget *parent)
    : QWidget(parent, Qt::Popup | Qt::FramelessWindowHint)
{
    setFixedWidth(520);
    setObjectName("launcher");
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(8, 8, 8, 8);
    root->setSpacing(6);

    m_search = new QLineEdit(this);
    m_search->setPlaceholderText("搜索会话名称、主机、标签... (Enter 连接, Esc 关闭)");
    m_list = new QListWidget(this);
    m_list->setMaximumHeight(360);
    root->addWidget(m_search);
    root->addWidget(m_list);

    connect(m_search, &QLineEdit::textChanged, this, &Launcher::onTextChanged);
    connect(m_list, &QListWidget::itemActivated, this, [this](QListWidgetItem *){
        int row = m_list->currentRow();
        if (row >= 0 && row < m_filtered.size()) {
            emit sessionActivated(m_filtered.at(row));
            hide();
        }
    });
    setSessions(sessions);
}

void Launcher::setSessions(const QList<Session> &sessions)
{
    m_all = sessions;
    onTextChanged(m_search->text());
}

void Launcher::showEvent(QShowEvent *e)
{
    QWidget::showEvent(e);
    m_search->clear();
    m_search->setFocus();
    // center on screen
    QRect screen = QApplication::primaryScreen()->availableGeometry();
    move(screen.center() - QPoint(width() / 2, height() / 2));
    onTextChanged("");
}

void Launcher::onTextChanged(const QString &text)
{
    m_filtered.clear();
    m_list->clear();
    QString q = text.trimmed().toLower();
    for (const Session &s : m_all) {
        if (q.isEmpty() || s.name.toLower().contains(q) ||
            s.host.toLower().contains(q) || s.tags.toLower().contains(q) ||
            protocolName(s.protocol).toLower().contains(q) ||
            s.group.toLower().contains(q)) {
            m_filtered.append(s);
            QString label = QString("[%1]  %2  —  %3:%4")
                            .arg(protocolName(s.protocol), s.name, s.host).arg(s.port);
            auto *it = new QListWidgetItem(label, m_list);
            it->setData(Qt::UserRole, s.id);
        }
    }
    if (m_list->count() > 0) m_list->setCurrentRow(0);
}

void Launcher::keyPressEvent(QKeyEvent *e)
{
    if (e->key() == Qt::Key_Escape) { hide(); e->accept(); return; }
    if (e->key() == Qt::Key_Down && m_search->hasFocus()) {
        m_list->setFocus();
        if (m_list->count() > 0) m_list->setCurrentRow(0);
        e->accept(); return;
    }
    if (e->key() == Qt::Key_Up && m_list->hasFocus() && m_list->currentRow() == 0) {
        m_search->setFocus(); e->accept(); return;
    }
    if (e->key() == Qt::Key_Return && m_search->hasFocus()) {
        if (m_filtered.size() > 0) {
            emit sessionActivated(m_filtered.at(0));
            hide();
        }
        e->accept(); return;
    }
    QWidget::keyPressEvent(e);
}
