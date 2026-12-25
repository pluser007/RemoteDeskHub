#include "sshwidget.h"
#include "terminalwidget.h"

#include <libssh/libssh.h>
#include <libssh/sftp.h>

#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QTabWidget>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QLineEdit>
#include <QPushButton>
#include <QLabel>
#include <QMessageBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QHeaderView>
#include <QTimer>
#include <QDebug>
#include <fcntl.h>
#include <cstdlib>

// Resolve a remote path (including "." / "..") to the server's canonical
// absolute path so the UI always shows a real, unambiguous directory and
// "上级" can compute the parent reliably.
static QString canonicalSftpPath(sftp_session sftp, const QString &path)
{
    char *c = sftp_canonicalize_path(sftp, path.toUtf8().constData());
    QString out = c ? QString::fromUtf8(c) : path;
    std::free(c);
    return out;
}

static QString joinRemotePath(const QString &dir, const QString &name)
{
    if (dir.isEmpty() || dir == "." || dir == "..") return name;
    return (dir.endsWith('/') ? dir : dir + "/") + name;
}

// Sortable SFTP row: column 0 = name (case-insensitive), column 1 = numeric
// byte size (directories use -1 so they group at one end), column 2 = type.
// QTreeWidget applies Ascending/Descending on top of operator<, so only the
// ascending order needs to be defined here.
class SftpItem : public QTreeWidgetItem
{
public:
    explicit SftpItem(QTreeWidget *view) : QTreeWidgetItem(view) {}
    bool operator<(const QTreeWidgetItem &other) const override
    {
        const int col = treeWidget() ? treeWidget()->sortColumn() : 0;
        if (col == 1) {
            const qint64 a = data(0, Qt::UserRole + 1).toLongLong();
            const qint64 b = other.data(0, Qt::UserRole + 1).toLongLong();
            if (a != b) return a < b;
        } else if (col == 2) {
            const QString a = text(2), b = other.text(2);
            if (a != b) return a < b;
        }
        return text(0).compare(other.text(0), Qt::CaseInsensitive) < 0;
    }
};

// ---------------- SshWorker ----------------

SshWorker::SshWorker(const Session &s, QObject *parent)
    : QThread(parent), m_session(s)
{
}

SshWorker::~SshWorker()
{
    stop();
}

void SshWorker::stop()
{
    m_running = false;
    // Wake any blocking libssh socket read without calling into libssh
    // concurrently from the GUI thread.
    QMutexLocker lk(&m_mutex);
    if (m_ssh) {
        int fd = ssh_get_fd(m_ssh);
        if (fd >= 0) shutdown(fd, SHUT_RDWR);
    }
}

void SshWorker::sendData(const QByteArray &data)
{
    QMutexLocker lk(&m_mutex);
    m_pendingWrite.append(data);
}

void SshWorker::resizePty(int cols, int rows)
{
    // Only record the requested size; libssh is not thread-safe so all calls
    // must happen inside run().
    QMutexLocker lk(&m_mutex);
    m_pendingCols = cols;
    m_pendingRows = rows;
    m_resizePending = true;
}

void SshWorker::requestSftpList(const QString &path)
{
    QMutexLocker lk(&m_mutex);
    m_pendingSftpList = path;
}

void SshWorker::sftpDownload(const QString &remotePath, const QString &localPath)
{
    QMutexLocker lk(&m_mutex);
    m_sftpTasks.append({1, remotePath, localPath});
}

void SshWorker::sftpUpload(const QString &localPath, const QString &remotePath)
{
    QMutexLocker lk(&m_mutex);
    m_sftpTasks.append({2, localPath, remotePath});
}

void SshWorker::sftpRemove(const QString &remotePath)
{
    QMutexLocker lk(&m_mutex);
    m_sftpTasks.append({3, remotePath, ""});
}

void SshWorker::run()
{
    m_running = true;
    ssh_key srvKey = nullptr;
    sftp_session sftp = nullptr;
    bool sftpHomeSent = false;
    int openRc = -1;
    int verbosity = SSH_LOG_NOLOG;
    int timeout = 12;
    QByteArray host = m_session.host.toUtf8();
    QByteArray user = m_session.username.toUtf8();
    unsigned int port = (unsigned int)m_session.port;
    int rc = -1, authRc = SSH_AUTH_ERROR;

    m_ssh = ssh_new();
    if (!m_ssh) { emit error("无法创建 SSH 会话"); emit finishedSession(); return; }

    ssh_options_set(m_ssh, SSH_OPTIONS_TIMEOUT, &timeout);
    ssh_options_set(m_ssh, SSH_OPTIONS_LOG_VERBOSITY, &verbosity);
    ssh_options_set(m_ssh, SSH_OPTIONS_HOST, host.constData());
    ssh_options_set(m_ssh, SSH_OPTIONS_PORT, &port);
    if (!user.isEmpty()) ssh_options_set(m_ssh, SSH_OPTIONS_USER, user.constData());

    rc = ssh_connect(m_ssh);
    if (rc != SSH_OK) {
        emit error(QString("连接失败: %1").arg(ssh_get_error(m_ssh)));
        goto cleanup;
    }
    if (!m_running) goto cleanup;

    // known-host check omitted

    if (!m_session.password.isEmpty()) {
        // The target sshd occasionally rejects the first password attempt; retry up to 3 times.
        for (int attempt = 0; attempt < 3 && authRc != SSH_AUTH_SUCCESS && m_running; ++attempt) {
            authRc = ssh_userauth_password(m_ssh, nullptr, m_session.password.toUtf8().constData());
            if (authRc != SSH_AUTH_SUCCESS) msleep(400);
        }
    } else {
        authRc = ssh_userauth_none(m_ssh, nullptr);
    }
    if (authRc != SSH_AUTH_SUCCESS) {
        emit error(QString("认证失败: %1").arg(ssh_get_error(m_ssh)));
        goto cleanup;
    }
    if (!m_running) goto cleanup;
    emit connected();
    m_channel = ssh_channel_new(m_ssh);
    openRc = m_channel ? ssh_channel_open_session(m_channel) : -1;
    if (!m_channel || openRc != SSH_OK) {
        emit error("无法打开 SSH 会话通道（SFTP 仍可用）");
        m_channel = nullptr;
    } else {
        int ptyTries = 0;
        while (ptyTries < 3 &&
               ssh_channel_request_pty_size(m_channel, "xterm-256color", 80, 24) != SSH_OK) {
            msleep(300);
            ++ptyTries;
        }
        if (ptyTries >= 3) emit error("无法请求 PTY（SFTP 仍可用）");
        else if (ssh_channel_request_shell(m_channel) != SSH_OK) {
            emit error("无法启动 Shell");
            ssh_channel_close(m_channel);
            ssh_channel_free(m_channel);
            m_channel = nullptr;
        }
    }
    while (m_running) {
        if (m_channel && ssh_channel_is_eof(m_channel)) {
            ssh_channel_close(m_channel);
            ssh_channel_free(m_channel);
            m_channel = nullptr;
        }
        // apply pending PTY size on the worker thread
        int rcols = 0, rrows = 0;
        {
            QMutexLocker lk(&m_mutex);
            if (m_resizePending) {
                rcols = m_pendingCols; rrows = m_pendingRows;
                m_resizePending = false;
            }
        }
        if (m_channel && rcols > 0)
            ssh_channel_change_pty_size(m_channel, rcols, rrows);

        // pending writes
        QByteArray toWrite;
        {
            QMutexLocker lk(&m_mutex);
            toWrite = m_pendingWrite; m_pendingWrite.clear();
        }
        if (!toWrite.isEmpty() && m_channel) {
            int n = ssh_channel_write(m_channel, toWrite.constData(), (uint32_t)toWrite.size());
            if (n < 0) { m_pendingWrite.prepend(toWrite); }
            else if (n < toWrite.size()) {
                QMutexLocker lk(&m_mutex);
                m_pendingWrite.prepend(toWrite.mid(n));
            }
        }

        // read stdout
        if (m_channel) {
            int avail = ssh_channel_poll_timeout(m_channel, 50, 0);
            if (avail > 0) {
                char buf[8192];
                int n = ssh_channel_read_nonblocking(m_channel, buf, sizeof(buf), 0);
                if (n > 0) emit dataReady(QByteArray(buf, n));
                else if (n < 0) { ssh_channel_close(m_channel); ssh_channel_free(m_channel); m_channel = nullptr; }
            }
        }

        // SFTP tasks
        if (!sftp) {
            QMutexLocker lk(&m_mutex);
            bool need = !m_pendingSftpList.isEmpty() || !m_sftpTasks.isEmpty();
            if (need) sftp = sftp_new(m_ssh);
            if (sftp && sftp_init(sftp) != SSH_OK) {
                sftp_free(sftp); sftp = nullptr;
                emit sftpMessage("SFTP 初始化失败");
            }
            if (sftp && !sftpHomeSent) {
                // Resolve the login user's initial directory (SFTP's ".") to a
                // canonical absolute path and tell the UI once.
                emit sftpHome(canonicalSftpPath(sftp, QStringLiteral(".")));
                sftpHomeSent = true;
            }
        }
        if (sftp) {
            QString listPath;
            QList<SftpTask> tasks;
            {
                QMutexLocker lk(&m_mutex);
                listPath = m_pendingSftpList; m_pendingSftpList.clear();
                tasks = m_sftpTasks; m_sftpTasks.clear();
            }
            if (!listPath.isEmpty()) {
                const QString absPath = canonicalSftpPath(sftp, listPath);
                sftp_dir dir = sftp_opendir(sftp, absPath.toUtf8().constData());
                if (dir) {
                    QStringList names, sizes, types;
                    sftp_attributes attr;
                    while ((attr = sftp_readdir(sftp, dir)) != nullptr) {
                        QString nm = QString::fromUtf8(attr->name);
                        if (nm == "." || nm == "..") { sftp_attributes_free(attr); continue; }
                        bool d = (attr->type == SSH_FILEXFER_TYPE_DIRECTORY);
                        names.append(nm);
                        sizes.append(d ? "" : QString::number((qint64)attr->size));
                        types.append(d ? "目录" : "文件");
                        sftp_attributes_free(attr);
                    }
                    sftp_closedir(dir);
                    emit sftpListing(absPath, names, sizes, types);
                } else {
                    emit sftpMessage("无法打开目录: " + absPath);
                }
            }
            for (const SftpTask &t : tasks) {
                if (t.type == 1) { // download
                    sftp_file f = sftp_open(sftp, t.a.toUtf8().constData(), O_RDONLY, 0);
                    if (!f) { emit sftpMessage("下载失败: " + t.a); continue; }
                    QFile out(t.b);
                    if (!out.open(QIODevice::WriteOnly)) {
                        emit sftpMessage("无法写入本地文件: " + t.b);
                        sftp_close(f); continue;
                    }
                    char buf[16384];
                    ssize_t n;
                    while ((n = sftp_read(f, buf, sizeof(buf))) > 0) out.write(buf, n);
                    out.close(); sftp_close(f);
                    emit sftpMessage("已下载: " + t.a);
                } else if (t.type == 2) { // upload
                    QFile in(t.a);
                    if (!in.open(QIODevice::ReadOnly)) { emit sftpMessage("无法读取本地文件"); continue; }
                    sftp_file f = sftp_open(sftp, t.b.toUtf8().constData(),
                                            O_WRONLY | O_CREAT | O_TRUNC, 0644);
                    if (!f) { emit sftpMessage("上传失败: " + t.b); in.close(); continue; }
                    char buf[16384];
                    qint64 n;
                    while ((n = in.read(buf, sizeof(buf))) > 0)
                        if (sftp_write(f, buf, (size_t)n) != n) break;
                    in.close(); sftp_close(f);
                    emit sftpMessage("已上传: " + t.b);
                } else if (t.type == 3) { // remove
                    if (sftp_unlink(sftp, t.a.toUtf8().constData()) == SSH_OK)
                        emit sftpMessage("已删除: " + t.a);
                    else
                        emit sftpMessage("删除失败: " + t.a);
                }
            }
        }
    }

cleanup:
    QMutexLocker lk(&m_mutex);
    if (sftp) { sftp_free(sftp); sftp = nullptr; }
    if (m_channel) { ssh_channel_close(m_channel); ssh_channel_free(m_channel); m_channel = nullptr; }
    if (m_ssh) { ssh_disconnect(m_ssh); ssh_free(m_ssh); m_ssh = nullptr; }
    m_running = false;
    emit finishedSession();
}

// ---------------- SshWidget ----------------

SshWidget::SshWidget(const Session &s, QWidget *parent)
    : QWidget(parent), m_session(s)
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    m_status = new QLabel(QString("连接中 %1:%2 ...").arg(s.host).arg(s.port), this);
    m_status->setObjectName("statusBar");
    root->addWidget(m_status);

    m_tabs = new QTabWidget(this);
    m_tabs->setTabsClosable(false);
    m_tabs->setDocumentMode(true);
    root->addWidget(m_tabs, 1);

    m_term = new TerminalWidget(this);
    m_tabs->addTab(m_term, "终端");

    // SFTP panel
    auto *sftpPanel = new QWidget(this);
    auto *vl = new QVBoxLayout(sftpPanel);
    auto *hl = new QHBoxLayout();
    m_pathEdit = new QLineEdit(QString(), sftpPanel);
    m_pathEdit->setPlaceholderText("登录目录 (回车跳转)");
    auto *btnUp = new QPushButton("上级", sftpPanel);
    auto *btnHome = new QPushButton("登录目录", sftpPanel);
    btnHome->setToolTip("返回登录用户的初始目录");
    auto *btnRefresh = new QPushButton("刷新", sftpPanel);
    auto *btnDownload = new QPushButton("下载", sftpPanel);
    auto *btnUpload = new QPushButton("上传", sftpPanel);
    auto *btnDelete = new QPushButton("删除", sftpPanel);
    hl->addWidget(new QLabel("路径:", sftpPanel));
    hl->addWidget(m_pathEdit, 1);
    hl->addWidget(btnUp); hl->addWidget(btnHome); hl->addWidget(btnRefresh);
    hl->addWidget(btnDownload); hl->addWidget(btnUpload); hl->addWidget(btnDelete);
    vl->addLayout(hl);
    m_files = new QTreeWidget(sftpPanel);
    m_files->setHeaderLabels({"名称", "大小", "类型"});
    m_files->setRootIsDecorated(false);
    m_files->setAlternatingRowColors(true);
    m_files->setSortingEnabled(true);
    m_files->sortByColumn(0, Qt::AscendingOrder);
    m_files->header()->setStretchLastSection(false);
    m_files->header()->setSectionsClickable(true);
    m_files->header()->setSortIndicatorShown(true);
    m_files->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_files->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_files->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    vl->addWidget(m_files, 1);
    m_tabs->addTab(sftpPanel, "SFTP 文件");

    connect(m_term, &TerminalWidget::keyData, this, [this](const QByteArray &d){
        if (m_worker) m_worker->sendData(d);
    });
    connect(m_term, &TerminalWidget::terminalResized, this, [this](int c, int r){
        if (m_worker) m_worker->resizePty(c, r);
    });
    connect(btnHome, &QPushButton::clicked, this, [this](){
        if (m_homePath.isEmpty()) return;
        m_currentPath = m_homePath;
        m_pathEdit->setText(m_homePath);
        refreshSftp();
    });
    connect(btnRefresh, &QPushButton::clicked, this, &SshWidget::refreshSftp);
    connect(btnUp, &QPushButton::clicked, this, [this](){
        // m_currentPath is always a canonical absolute path (e.g. /home/user);
        // strip trailing '/', then cut at the last '/' to go to the parent.
        QString p = m_currentPath;
        while (p.length() > 1 && p.endsWith('/')) p.chop(1);
        int i = p.lastIndexOf('/');
        if (i <= 0) p = "/";
        else p = p.left(i);
        m_currentPath = p;
        m_pathEdit->setText(p);
        refreshSftp();
    });
    connect(m_pathEdit, &QLineEdit::returnPressed, this, [this](){
        m_currentPath = m_pathEdit->text(); refreshSftp();
    });
    connect(m_files, &QTreeWidget::itemDoubleClicked, this, &SshWidget::onSftpDoubleClicked);
    connect(btnDownload, &QPushButton::clicked, this, &SshWidget::onSftpDownload);
    connect(btnUpload, &QPushButton::clicked, this, &SshWidget::onSftpUpload);
    connect(btnDelete, &QPushButton::clicked, this, &SshWidget::onSftpDelete);

    m_worker = new SshWorker(s, this);
    connect(m_worker, &SshWorker::connected, this, &SshWidget::onConnected);
    connect(m_worker, &SshWorker::dataReady, this, &SshWidget::onData);
    connect(m_worker, &SshWorker::error, this, &SshWidget::onError);
    connect(m_worker, &SshWorker::finishedSession, this, &SshWidget::onFinished);
    connect(m_worker, &SshWorker::sftpHome, this, [this](const QString &home){
        m_homePath = home;
        m_currentPath = home;
        m_pathEdit->setText(home);
    });
    connect(m_worker, &SshWorker::sftpListing, this, &SshWidget::onSftpListing);
    connect(m_worker, &SshWorker::sftpMessage, this, &SshWidget::onSftpMessage);
    m_worker->start();
    // Kick off SFTP initialization (worker only creates the sftp session when a
    // list/task is pending); sftpHome + sftpListing will populate the panel.
    m_worker->requestSftpList(QStringLiteral("."));
    m_term->setFocus();
}

SshWidget::~SshWidget()
{
    if (m_worker) { m_worker->stop(); m_worker->wait(3000); }
}

void SshWidget::onConnected()
{
    m_status->setText(QString("已连接 SSH  %1@%2:%3").arg(m_session.username, m_session.host).arg(m_session.port));
    emit statusChanged("已连接");
    m_worker->resizePty(m_term->cols(), m_term->rows());
}

void SshWidget::onData(const QByteArray &data)
{
    m_term->feed(data);
}

void SshWidget::onError(const QString &msg)
{
    m_status->setText("错误: " + msg);
    emit statusChanged(msg);
    if (!m_errorDialogShown) {
        m_errorDialogShown = true;
        QMessageBox mb(this);
        mb.setIcon(QMessageBox::Warning);
        mb.setWindowTitle("连接失败");
        mb.setText(msg);
        QPushButton *bOk = mb.addButton("确定(&O)", QMessageBox::AcceptRole);
        mb.setDefaultButton(bOk);
        mb.exec();
    }
}

void SshWidget::onFinished()
{
    m_status->setText(m_status->text() + "  [会话已结束]");
    emit statusChanged("已断开");
}

void SshWidget::onPtyResized(int cols, int rows)
{
    m_worker->resizePty(cols, rows);
}

void SshWidget::refreshSftp()
{
    if (m_worker) m_worker->requestSftpList(m_currentPath);
}

void SshWidget::onSftpListing(const QString &path, const QStringList &names,
                              const QStringList &sizes, const QStringList &types)
{
    m_currentPath = path;
    m_pathEdit->setText(path);
    // Disable sorting while inserting to avoid O(n^2) re-sorts; re-enable once
    // to apply the current sort column/order to the whole listing.
    m_files->setSortingEnabled(false);
    m_files->clear();
    for (int i = 0; i < names.size(); ++i) {
        const bool isDir = (types.at(i) == "目录");
        auto *it = new SftpItem(m_files);
        it->setText(0, names.at(i));
        it->setText(1, sizes.at(i));
        it->setText(2, types.at(i));
        it->setData(0, Qt::UserRole, isDir);
        // Numeric size for column-1 sorting; directories sort as -1.
        it->setData(0, Qt::UserRole + 1, isDir ? (qint64)-1 : sizes.at(i).toLongLong());
    }
    m_files->setSortingEnabled(true);
    m_status->setText("SFTP: " + path + QString(" (%1 项)").arg(names.size()));
}

void SshWidget::onSftpDoubleClicked(QTreeWidgetItem *item, int)
{
    if (!item) return;
    if (item->data(0, Qt::UserRole).toBool()) {
        QString nm = item->text(0);
        m_currentPath = joinRemotePath(m_currentPath, nm);
        m_pathEdit->setText(m_currentPath);
        refreshSftp();
    } else {
        onSftpDownload();
    }
}

void SshWidget::onSftpDownload()
{
    auto *it = m_files->currentItem();
    if (!it || it->data(0, Qt::UserRole).toBool()) return;
    QString local = QFileDialog::getSaveFileName(this, "保存到本地", it->text(0));
    if (local.isEmpty()) return;
    QString remote = joinRemotePath(m_currentPath, it->text(0));
    m_worker->sftpDownload(remote, local);
}

void SshWidget::onSftpUpload()
{
    QString local = QFileDialog::getOpenFileName(this, "选择上传文件");
    if (local.isEmpty()) return;
    QFileInfo fi(local);
    QString remote = joinRemotePath(m_currentPath, fi.fileName());
    m_worker->sftpUpload(local, remote);
    QTimer::singleShot(400, this, &SshWidget::refreshSftp);
}

void SshWidget::onSftpDelete()
{
    auto *it = m_files->currentItem();
    if (!it) return;
    QString nm = it->text(0);
    QMessageBox mb(this);
    mb.setIcon(QMessageBox::Question);
    mb.setWindowTitle("确认删除");
    mb.setText("确定删除 " + nm + " ?");
    QPushButton *bYes = mb.addButton("是(&Y)", QMessageBox::YesRole);
    mb.addButton("否(&N)", QMessageBox::NoRole);
    mb.setDefaultButton(bYes);
    mb.exec();
    if (mb.clickedButton() != bYes) return;
    QString remote = joinRemotePath(m_currentPath, nm);
    m_worker->sftpRemove(remote);
    QTimer::singleShot(400, this, &SshWidget::refreshSftp);
}

void SshWidget::onSftpMessage(const QString &msg)
{
    m_status->setText("SFTP: " + msg);
}
