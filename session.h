#ifndef SESSION_H
#define SESSION_H

#include <QString>
#include <QList>
#include <QDateTime>
#include <QVariant>
#include <QSqlDatabase>

enum class Protocol {
    SSH,
    VNC,
    RDP
};

QString protocolName(Protocol p);
Protocol protocolFromName(const QString &s);

struct Session {
    int id = 0;
    QString name;
    Protocol protocol = Protocol::SSH;
    QString host;
    int port = 22;
    QString username;
    QString password;       // plaintext in memory only
    QString group;
    QString tags;
    QString notes;
    // protocol specific options
    int width = 1280;
    int height = 800;
    int colorDepth = 32;
    bool fullScreen = false;
    bool sshTunnel = false;   // VNC over SSH tunnel
    int sshTunnelPort = 22;
    QString vncPassword;      // VNC auth password when SSH tunnel uses session password for SSH
    int vncEncoding = 0;      // 0 auto, 1 tight, 2 ultra, 3 zrle, 4 zlib, 5 hextile, 6 raw
    int vncCompressLevel = -1; // -1 server default, 0..9
    int vncQualityLevel = -1;  // -1 server default, 0..9
    int vncCursorMode = 1;    // 0 server cursor (local hidden), 1 local cursor (default), 2 both
    QString domain;           // RDP domain
    bool rdpAdaptWindow = false;    // RDP: desktop resolution follows client window
    bool rdpAutoFullScreen = false; // RDP: enter true fullscreen on connect
    int rdpDesktopScale = 100;      // RDP: Windows desktop scaling (100/125/150/200/250/300)
    QString keyFile;          // SSH private key
    QDateTime createdAt;
    QDateTime updatedAt;

    int defaultPort() const;
    bool isValid() const;
};

struct ConnectionHistory {
    int sessionId = 0;
    QString name;
    QString protocol;
    QString host;
    int port = 0;
    QString username;
    QString password;
    QDateTime connectedAt;
};

class SessionStore {
public:
    static SessionStore &instance();

    QList<Session> all() const;
    bool add(Session &s);
    bool update(const Session &s);
    bool remove(int id);
    Session get(int id) const;

    QStringList groups() const;
    bool addGroup(const QString &name);
    bool removeGroup(const QString &name);

    void recordConnection(const Session &s);
    QList<ConnectionHistory> history(int limit = 10) const;
    void clearHistory();

private:
    SessionStore();
    QSqlDatabase db() const;
    void init();
    static QString encrypt(const QString &plain);
    static QString decrypt(const QString &cipher);
};

#endif // SESSION_H
