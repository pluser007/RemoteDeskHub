#include "dataexportdialog.h"

#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QHeaderView>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QPushButton>
#include <QLabel>
#include <QDialogButtonBox>
#include <QFont>

DataExportDialog::DataExportDialog(const QList<Session> &sessions, QWidget *parent)
    : QDialog(parent), m_sessions(sessions)
{
    setWindowTitle("导出连接数据 — 选择会话");
    resize(640, 460);

    auto *root = new QVBoxLayout(this);
    root->addWidget(new QLabel("勾选需要导出的会话（可单选或复选），分组行可一键勾选整组："));

    m_tree = new QTreeWidget(this);
    m_tree->setHeaderLabels({"名称 / 分组", "协议", "地址", "端口"});
    m_tree->setRootIsDecorated(true);
    m_tree->setAlternatingRowColors(true);
    m_tree->setIndentation(16);
    m_tree->header()->setStretchLastSection(false);
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_tree->header()->setSectionResizeMode(2, QHeaderView::Stretch);
    m_tree->header()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    root->addWidget(m_tree, 1);

    auto *tools = new QHBoxLayout();
    auto *btnAll = new QPushButton("全选", this);
    auto *btnNone = new QPushButton("全不选", this);
    auto *btnInvert = new QPushButton("反选", this);
    tools->addWidget(btnAll);
    tools->addWidget(btnNone);
    tools->addWidget(btnInvert);
    tools->addStretch(1);
    m_count = new QLabel(this);
    tools->addWidget(m_count);
    root->addLayout(tools);

    auto *btnBar = new QHBoxLayout();
    btnBar->addStretch(1);
    auto *btnOk = new QPushButton("导出所选", this);
    auto *btnCancel = new QPushButton("取消", this);
    btnOk->setDefault(true);
    btnOk->setMinimumWidth(96);
    btnCancel->setMinimumWidth(80);
    btnBar->addWidget(btnOk);
    btnBar->addWidget(btnCancel);
    root->addLayout(btnBar);

    QMap<QString, QTreeWidgetItem *> groups;
    for (const Session &s : m_sessions) {
        QString g = s.group.isEmpty() ? "默认分组" : s.group;
        if (!groups.contains(g)) {
            auto *gi = new QTreeWidgetItem(m_tree);
            gi->setText(0, g);
            gi->setData(0, Qt::UserRole, -1);
            gi->setFlags(gi->flags() | Qt::ItemIsUserCheckable);
            gi->setCheckState(0, Qt::Checked);
            QFont f = gi->font(0); f.setBold(true); gi->setFont(0, f);
            gi->setExpanded(true);
            groups.insert(g, gi);
        }
        auto *it = new QTreeWidgetItem(groups.value(g));
        it->setText(0, s.name);
        it->setText(1, protocolName(s.protocol));
        it->setText(2, s.host);
        it->setText(3, QString::number(s.port));
        it->setData(0, Qt::UserRole, s.id);
        it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
        it->setCheckState(0, Qt::Checked);
    }

    connect(m_tree, &QTreeWidget::itemChanged, this, &DataExportDialog::onItemChanged);
    connect(btnAll, &QPushButton::clicked, this, &DataExportDialog::selectAll);
    connect(btnNone, &QPushButton::clicked, this, &DataExportDialog::selectNone);
    connect(btnInvert, &QPushButton::clicked, this, &DataExportDialog::invertSelection);
    connect(btnOk, &QPushButton::clicked, this, &QDialog::accept);
    connect(btnCancel, &QPushButton::clicked, this, &QDialog::reject);

    m_tree->blockSignals(true);
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i)
        refreshGroupCheckState(m_tree->topLevelItem(i));
    m_tree->blockSignals(false);
    m_count->setText(QString("已选 %1 / %2 条").arg(selectedSessions().size()).arg(m_sessions.size()));
}

void DataExportDialog::refreshGroupCheckState(QTreeWidgetItem *group)
{
    int checked = 0;
    for (int j = 0; j < group->childCount(); ++j)
        if (group->child(j)->checkState(0) == Qt::Checked) ++checked;
    Qt::CheckState st = checked == 0 ? Qt::Unchecked
                      : (checked == group->childCount() ? Qt::Checked : Qt::PartiallyChecked);
    if (group->checkState(0) != st) group->setCheckState(0, st);
}

void DataExportDialog::onItemChanged(QTreeWidgetItem *item, int)
{
    m_tree->blockSignals(true);
    if (item && item->data(0, Qt::UserRole).toInt() < 0) {
        // group toggled: cycle checked <-> unchecked (partial becomes checked)
        Qt::CheckState st = item->checkState(0);
        if (st == Qt::PartiallyChecked) {
            st = Qt::Checked;
            item->setCheckState(0, st);
        }
        for (int j = 0; j < item->childCount(); ++j) item->child(j)->setCheckState(0, st);
    } else if (item && item->parent()) {
        refreshGroupCheckState(item->parent());
    }
    m_tree->blockSignals(false);
    m_count->setText(QString("已选 %1 / %2 条").arg(selectedSessions().size()).arg(m_sessions.size()));
}

void DataExportDialog::setAllChecked(Qt::CheckState state)
{
    m_tree->blockSignals(true);
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
        QTreeWidgetItem *g = m_tree->topLevelItem(i);
        for (int j = 0; j < g->childCount(); ++j) g->child(j)->setCheckState(0, state);
        refreshGroupCheckState(g);
    }
    m_tree->blockSignals(false);
    m_count->setText(QString("已选 %1 / %2 条").arg(selectedSessions().size()).arg(m_sessions.size()));
}

void DataExportDialog::selectAll() { setAllChecked(Qt::Checked); }
void DataExportDialog::selectNone() { setAllChecked(Qt::Unchecked); }

void DataExportDialog::invertSelection()
{
    m_tree->blockSignals(true);
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
        QTreeWidgetItem *g = m_tree->topLevelItem(i);
        for (int j = 0; j < g->childCount(); ++j) {
            QTreeWidgetItem *it = g->child(j);
            it->setCheckState(0, it->checkState(0) == Qt::Checked ? Qt::Unchecked : Qt::Checked);
        }
        refreshGroupCheckState(g);
    }
    m_tree->blockSignals(false);
    m_count->setText(QString("已选 %1 / %2 条").arg(selectedSessions().size()).arg(m_sessions.size()));
}

QList<Session> DataExportDialog::selectedSessions() const
{
    QMap<int, Session> byId;
    for (const Session &s : m_sessions) byId.insert(s.id, s);
    QList<Session> out;
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
        QTreeWidgetItem *g = m_tree->topLevelItem(i);
        for (int j = 0; j < g->childCount(); ++j) {
            QTreeWidgetItem *it = g->child(j);
            if (it->checkState(0) != Qt::Checked) continue;
            int id = it->data(0, Qt::UserRole).toInt();
            if (byId.contains(id)) out.append(byId.value(id));
        }
    }
    return out;
}
