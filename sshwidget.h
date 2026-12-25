#ifndef SSHWIDGET_H
#define SSHWIDGET_H

#include "session.h"
#include <QWidget>
#include <QThread>
#include <QByteArray>
#include <QMutex>

struct ssh_session_struct;
struct ssh_channel_struct;
typedef struct ssh_session_struct *ssh_session;
typedef struct ssh_channel_struct *ssh_channel;

class TerminalWidget;
class QTabWidget;
class QTreeWidget;
class QTreeWidgetItem;
class QLabel;
class QLineEdit;
class QPushButton;

class SshWorker : public QThread
{
    Q_OBJECT
public:
    SshWorker(const Session &s, QObject *parent = nullptr);
    ~SshWorker() override;
    void stop();
    void sendData(const QByteArray &data);
    void resizePty(int cols, int rows);
    void requestSftpList(const QString &path);
    void sftpDownload(const QString &remotePath, const QString &localPath);
    void sftpUpload(const QString &localPath, const QString &remotePath);
    void sftpRemove(const QString &remotePath);

signals:
    void connected();
    void dataReady(const QByteArray &data);
    void error(const QString &msg);
    void finishedSession();
    void sftpListing(const QString &path, const QStringList &names,
                     const QStringList &sizes, const QStringList &types);
    void sftpHome(const QString &path);
    void sftpMessage(const QString &msg);

protected:
    void run() override;

private:
    Session m_session;
    volatile bool m_running = false;
    mutable QMutex m_mutex;
    ssh_session m_ssh = nullptr;
    ssh_channel m_channel = nullptr;
    QByteArray m_pendingWrite;
    int m_pendingCols = 80, m_pendingRows = 24;
    bool m_resizePending = false;
    QString m_pendingSftpList;
    struct SftpTask { int type; QString a, b; }; // 1=download 2=upload 3=remove
    QList<SftpTask> m_sftpTasks;
};

class SshWidget : public QWidget
{
    Q_OBJECT
public:
    explicit SshWidget(const Session &s, QWidget *parent = nullptr);
    ~SshWidget() override;

signals:
    void statusChanged(const QString &status);

private slots:
    void onConnected();
    void onData(const QByteArray &data);
    void onError(const QString &msg);
    void onFinished();
    void onPtyResized(int cols, int rows);
    void onSftpListing(const QString &path, const QStringList &names,
                       const QStringList &sizes, const QStringList &types);
    void onSftpMessage(const QString &msg);
    void refreshSftp();
    void onSftpDoubleClicked(QTreeWidgetItem *item, int col);
    void onSftpDownload();
    void onSftpUpload();
    void onSftpDelete();

private:
    Session m_session;
    SshWorker *m_worker = nullptr;
    TerminalWidget *m_term = nullptr;
    QTabWidget *m_tabs = nullptr;
    QTreeWidget *m_files = nullptr;
    QLineEdit *m_pathEdit = nullptr;
    QLabel *m_status = nullptr;
    QString m_currentPath;
    QString m_homePath;
    bool m_errorDialogShown = false;
};

#endif // SSHWIDGET_H
