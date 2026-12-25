#include "sshtunnel.h"

#include <QByteArray>
#include <chrono>
#include <cerrno>
#include <cstring>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

SshTunnel::SshTunnel(const Session &s)
    : m_session(s)
{
}

SshTunnel::~SshTunnel()
{
    stop();
}

void SshTunnel::stop()
{
    m_running = false;
    // Wake poll()/recv()/send() without touching libssh from this thread.
    int lfd = m_listenFd.load();
    if (lfd >= 0) shutdown(lfd, SHUT_RDWR);
    int cfd = m_clientFd.load();
    if (cfd >= 0) shutdown(cfd, SHUT_RDWR);
    if (m_thread.joinable()) m_thread.join();
    release();
}

void SshTunnel::release()
{
    int lfd = m_listenFd.exchange(-1);
    if (lfd >= 0) close(lfd);
    int cfd = m_clientFd.exchange(-1);
    if (cfd >= 0) close(cfd);
    if (m_ssh) {
        ssh_disconnect(m_ssh);
        ssh_free(m_ssh);
        m_ssh = nullptr;
    }
}

int SshTunnel::start(QString *error)
{
    const QByteArray host = m_session.host.toUtf8();
    const QByteArray user = m_session.username.toUtf8();
    unsigned int sshPort = (unsigned int)(m_session.sshTunnelPort > 0 ? m_session.sshTunnelPort : 22);
    int timeout = 12;
    int verbosity = SSH_LOG_NOLOG;

    m_ssh = ssh_new();
    if (!m_ssh) {
        m_error = "无法创建 SSH 会话";
        if (error) *error = m_error;
        return -1;
    }
    ssh_options_set(m_ssh, SSH_OPTIONS_TIMEOUT, &timeout);
    ssh_options_set(m_ssh, SSH_OPTIONS_LOG_VERBOSITY, &verbosity);
    ssh_options_set(m_ssh, SSH_OPTIONS_HOST, host.constData());
    ssh_options_set(m_ssh, SSH_OPTIONS_PORT, &sshPort);
    if (!user.isEmpty()) ssh_options_set(m_ssh, SSH_OPTIONS_USER, user.constData());

    if (ssh_connect(m_ssh) != SSH_OK) {
        m_error = QString("SSH 隧道连接失败: %1").arg(ssh_get_error(m_ssh));
        if (error) *error = m_error;
        release();
        return -1;
    }

    int authRc = SSH_AUTH_ERROR;
    if (!m_session.keyFile.isEmpty()) {
        ssh_key key = nullptr;
        if (ssh_pki_import_privkey_file(m_session.keyFile.toUtf8().constData(),
                                        nullptr, nullptr, nullptr, &key) == SSH_OK) {
            authRc = ssh_userauth_publickey(m_ssh, nullptr, key);
            ssh_key_free(key);
        }
    }
    if (authRc != SSH_AUTH_SUCCESS && !m_session.password.isEmpty()) {
        for (int attempt = 0; attempt < 3 && authRc != SSH_AUTH_SUCCESS; ++attempt) {
            authRc = ssh_userauth_password(m_ssh, nullptr, m_session.password.toUtf8().constData());
            if (authRc != SSH_AUTH_SUCCESS)
                std::this_thread::sleep_for(std::chrono::milliseconds(300));
        }
    }
    if (authRc != SSH_AUTH_SUCCESS)
        authRc = ssh_userauth_none(m_ssh, nullptr);
    if (authRc != SSH_AUTH_SUCCESS) {
        m_error = QString("SSH 隧道认证失败: %1").arg(ssh_get_error(m_ssh));
        if (error) *error = m_error;
        release();
        return -1;
    }

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        m_error = "无法创建本地转发套接字";
        if (error) *error = m_error;
        release();
        return -1;
    }
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (bind(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) < 0 ||
        listen(fd, 4) < 0) {
        m_error = QString("无法监听本地转发端口: %1").arg(strerror(errno));
        if (error) *error = m_error;
        close(fd);
        release();
        return -1;
    }
    socklen_t addrLen = sizeof(addr);
    if (getsockname(fd, reinterpret_cast<sockaddr *>(&addr), &addrLen) < 0) {
        m_error = "无法获取本地转发端口";
        if (error) *error = m_error;
        close(fd);
        release();
        return -1;
    }
    int localPort = ntohs(addr.sin_port);
    m_listenFd = fd;
    m_running = true;
    m_thread = std::thread(&SshTunnel::forwardLoop, this);
    return localPort;
}

void SshTunnel::forwardLoop()
{
    const QByteArray remoteHost = "127.0.0.1";
    const int remotePort = m_session.port > 0 ? m_session.port : 5900;
    while (m_running.load()) {
        pollfd pf{m_listenFd.load(), POLLIN, 0};
        int pr = poll(&pf, 1, 200);
        if (pr <= 0) continue;
        int cfd = accept(m_listenFd.load(), nullptr, nullptr);
        if (cfd < 0) {
            if (errno == EINTR || errno == EAGAIN) continue;
            if (!m_running.load()) break;
            continue;
        }
        m_clientFd = cfd;

        ssh_channel ch = ssh_channel_new(m_ssh);
        if (!ch || ssh_channel_open_forward(ch, remoteHost.constData(), remotePort,
                                            "127.0.0.1", 0) != SSH_OK) {
            shutdown(cfd, SHUT_RDWR);
            close(cfd);
            m_clientFd = -1;
            if (ch) ssh_channel_free(ch);
            continue;
        }
        ssh_channel_set_blocking(ch, 0);

        char buf[16384];
        while (m_running.load()) {
            int avail = ssh_channel_poll_timeout(ch, 20, 0);
            if (avail > 0) {
                int n = ssh_channel_read_nonblocking(ch, buf, sizeof(buf), 0);
                if (n > 0) {
                    int off = 0;
                    while (off < n) {
                        int w = send(cfd, buf + off, n - off, MSG_NOSIGNAL);
                        if (w <= 0) goto closeConn;
                        off += w;
                    }
                } else if (n < 0) {
                    goto closeConn;
                }
            } else if (avail < 0) {
                goto closeConn;
            }

            pollfd lp{cfd, POLLIN, 0};
            int lr = poll(&lp, 1, 0);
            if (lr > 0 && (lp.revents & (POLLIN | POLLHUP | POLLERR))) {
                int n = recv(cfd, buf, sizeof(buf), 0);
                if (n > 0) {
                    int off = 0;
                    while (off < n) {
                        int w = ssh_channel_write(ch, buf + off, (uint32_t)(n - off));
                        if (w <= 0) goto closeConn;
                        off += w;
                    }
                } else {
                    goto closeConn;
                }
            }
        }
    closeConn:
        shutdown(cfd, SHUT_RDWR);
        close(cfd);
        m_clientFd = -1;
        ssh_channel_close(ch);
        ssh_channel_free(ch);
    }
}
