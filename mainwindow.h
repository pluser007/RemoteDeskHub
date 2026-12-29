#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include "session.h"
#include <QMainWindow>
#include <QList>
#include <QMap>
#include <QHash>
#include <QSystemTrayIcon>

class QTreeWidget;
class QTreeWidgetItem;
class QTabWidget;
class QLineEdit;
class QLabel;
class QMenu;
class QSystemTrayIcon;
class TitleBar;

class MainWindow : public QMainWindow
{
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

protected:
    void closeEvent(QCloseEvent *) override;
    void keyPressEvent(QKeyEvent *) override;
    void changeEvent(QEvent *) override;
    bool eventFilter(QObject *obj, QEvent *ev) override;

private slots:
    void reloadSessions();
    void openSession(const Session &s);
    void onSessionDoubleClicked(QTreeWidgetItem *item, int col);
    void onAddSession();
    void onEditSession();
    void onDeleteSession();
    void onImport1Remote();
    void onExport1Remote();
    void onBackupData();
    void onRestoreData();
    void onTabClose(int index);
    void onTrayActivated(QSystemTrayIcon::ActivationReason reason);
    void onQuickConnect();
    void onTreeContextMenu(const QPoint &pos);
    void onTabContextMenu(const QPoint &pos);
    void setImmersive(bool on);
    void rebuildHistoryMenu();

private:
    QWidget *createProtocolWidget(const Session &s);
    QTreeWidgetItem *findItem(int id) const;
    void restoreChrome();
    QString uniqueSessionName(const QString &base) const;
    QString promptGroupName(const QString &title, const QString &defaultValue = QString());

    QList<Session> m_sessions;
    QTreeWidget *m_tree = nullptr;
    QTabWidget *m_tabs = nullptr;
    QLineEdit *m_filter = nullptr;
    QWidget *m_leftPanel = nullptr;
    QSystemTrayIcon *m_tray = nullptr;
    TitleBar *m_titleBar = nullptr;
    QMenu *m_historyMenu = nullptr;
    QMap<int, QWidget *> m_openTabs;
    QHash<QWidget *, Session> m_tabSessions;
};

#endif // MAINWINDOW_H
