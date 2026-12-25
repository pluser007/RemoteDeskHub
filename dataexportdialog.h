#ifndef DATAEXPORTDIALOG_H
#define DATAEXPORTDIALOG_H

#include "session.h"
#include <QDialog>
#include <QList>

class QTreeWidget;
class QTreeWidgetItem;
class QLabel;

// Lets the user pick a single session or multiple sessions to export.
class DataExportDialog : public QDialog
{
    Q_OBJECT
public:
    explicit DataExportDialog(const QList<Session> &sessions, QWidget *parent = nullptr);
    QList<Session> selectedSessions() const;

private slots:
    void onItemChanged(QTreeWidgetItem *item, int column);
    void selectAll();
    void selectNone();
    void invertSelection();

private:
    void refreshGroupCheckState(QTreeWidgetItem *group);
    void setAllChecked(Qt::CheckState state);

    QTreeWidget *m_tree = nullptr;
    QLabel *m_count = nullptr;
    QList<Session> m_sessions;
};

#endif // DATAEXPORTDIALOG_H
