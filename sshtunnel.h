#ifndef SSHTUNNEL_H
#define SSHTUNNEL_H

#include "session.h"
#include <libssh/libssh.h>
#include <QString>
#include <atomic>
#include <thread>

// Local port forwarder over an encrypted libssh connection:
//   127.0.0.1:<localPort>  ->  SSH  ->  127.0.0.1:<remotePort> on SSH host
// All libssh calls happen either in start() (before the worker thread exists)
// or inside forwardLoop(); stop() only wakes sockets via shutdown().
class SshTunnel
{
public:
    explicit SshTunnel(const Session &s);
    ~SshTunnel();

    // Returns the local listening TCP port on success, -1 on failure.
    int start(QString *error = nullptr);
    void stop();
    QString errorString() const { return m_error; }

private:
    void forwardLoop();
    void release();

    Session m_session;
    ssh_session m_ssh = nullptr;
    std::atomic<int> m_listenFd{-1};
    std::atomic<int> m_clientFd{-1};
    std::atomic<bool> m_running{false};
    std::thread m_thread;
    QString m_error;
};

#endif // SSHTUNNEL_H
